// paraLLEl-GS (Vulkan compute, LGPL-3.0+) as a raw GSRasterBackend. Adapted from upstream PR #285
// (gs_parallel_backend.cpp) without its GL interop: the device is headless and Present reads the scanout
// back into PresentationFrame::pixels, which the host window and the test-mode dumps already consume.
#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "runtime/ps2_memory.h"
#include "gs_interface.hpp"
#include "context.hpp"
#include "device.hpp"
#include "thread_id.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include "runtime/ps2_present_sync.h"
#include <sstream>
#include <stdexcept>
#include <utility>
#include <condition_variable>
#include <deque>
#include <thread>

#ifndef BL3_CACHED_ENV
// Environment lookups are expensive on Windows (CRT lock + linear scan) and several sit on per-command,
// per-packet or per-dispatch paths. The environment does not change while the game runs, so read once.
#define BL3_CACHED_ENV(name) ([]() -> const char * { static const char *const cachedValue = std::getenv(name); return cachedValue; }())
#endif

namespace
{
    constexpr size_t VramSize = 4 * 1024 * 1024;
    uint64_t word(const void *data)
    {
        uint64_t value;
        std::memcpy(&value, data, 8);
        return value;
    }

    unsigned bitsPerPixel(unsigned psm)
    {
        switch (psm & 63)
        {
        case GS_PSM_CT24:
        case GS_PSM_Z24:
            return 24;
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
            return 16;
        case GS_PSM_T8:
        case GS_PSM_T8H:
            return 8;
        case GS_PSM_T4:
        case GS_PSM_T4HL:
        case GS_PSM_T4HH:
            return 4;
        default:
            return 32;
        }
    }

    // BL3_PGS_SSAA=1|2|4|8|16 picks paraLLEl-GS super-sampling (default 4). paraLLEl-GS clamps the
    // rate to what the GPU supports (X4 always; X8/X16 need variable subgroup sizes 8..64 / 16..64).
    ParallelGS::SuperSampling superSamplingFromEnv()
    {
        const char *value = std::getenv("BL3_PGS_SSAA");
        if (!value || !*value)
            return ParallelGS::SuperSampling::X4;
        switch (std::strtoul(value, nullptr, 10))
        {
        case 1:
            return ParallelGS::SuperSampling::X1;
        case 2:
            return ParallelGS::SuperSampling::X2;
        case 4:
            return ParallelGS::SuperSampling::X4;
        case 8:
            return ParallelGS::SuperSampling::X8;
        case 16:
            return ParallelGS::SuperSampling::X16;
        default:
            std::cerr << "[pgs] ignoring BL3_PGS_SSAA=" << value << " (expected 1, 2, 4, 8 or 16); using 4" << std::endl;
            return ParallelGS::SuperSampling::X4;
        }
    }

    // Page range [offset, offset + size) of VRAM covered by a FRAME/SCISSOR clear. A host write
    // invalidates the super-samples of every page it maps, so a whole-VRAM map would also drop the
    // SSAA data of the front buffer that is about to be scanned out. Returns false when the range
    // cannot be bounded safely (unknown PSM, scissor wider than FBW, wrap past the end of VRAM).
    bool framebufferPageRange(const GSContext &context, size_t &offset, size_t &size)
    {
        constexpr size_t PageBytes = 8192;
        uint32_t pageHeight = 0;
        switch (context.frame.psm & 63)
        {
        case GS_PSM_CT32:
        case GS_PSM_CT24:
        case GS_PSM_Z32:
        case GS_PSM_Z24:
            pageHeight = 32;
            break;
        case GS_PSM_CT16:
        case GS_PSM_CT16S:
        case GS_PSM_Z16:
        case GS_PSM_Z16S:
            pageHeight = 64;
            break;
        default:
            return false;
        }
        // Same extents GSCpuBackend::ClearFramebuffer writes: [x0, max(x0, x1)] x [y0, max(y0, y1)].
        const uint32_t fbw = context.frame.fbw;
        const uint32_t x1 = std::max<uint32_t>(context.scissor.x0, context.scissor.x1);
        const uint32_t y1 = std::max<uint32_t>(context.scissor.y0, context.scissor.y1);
        if (!fbw || x1 >= fbw * 64u)
            return false;
        const size_t pages = size_t(fbw) * (size_t(y1) / pageHeight + 1u);
        const size_t begin = size_t(context.frame.fbp) * PageBytes;
        if (begin + pages * PageBytes > VramSize)
            return false;
        offset = begin;
        size = pages * PageBytes;
        return true;
    }

    using Reader = uint32_t (*)(uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t);
    using Writer = void (*)(uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    struct PixelAccess
    {
        Reader read;
        Writer write;
    };

    PixelAccess pixelAccess(unsigned psm)
    {
        using namespace GSMem;
        switch (psm & 63)
        {
#define PSM(id, name) \
    case GS_PSM_##id: \
        return {Read##name, Write##name}
            PSM(CT32, CT32);
            PSM(CT24, CT24);
            PSM(CT16, CT16);
            PSM(CT16S, CT16S);
            PSM(T8, P8);
            PSM(T8H, P8H);
            PSM(T4, P4);
            PSM(T4HL, P4HL);
            PSM(T4HH, P4HH);
            PSM(Z32, Z32);
            PSM(Z24, Z24);
            PSM(Z16, Z16);
            PSM(Z16S, Z16S);
#undef PSM
        default:
            return {ReadNull, WriteNull};
        }
    }

    // Headless Vulkan device (no surface, no GL). Granite picks the discrete GPU first;
    // GRANITE_VULKAN_DEVICE_INDEX overrides it.
    struct HeadlessDevice
    {
        Vulkan::Context context;
        Vulkan::Device device;
        HeadlessDevice()
        {
            if (!Vulkan::Context::init_loader(nullptr))
                throw std::runtime_error("parallel-gs: Vulkan loader unavailable");
            context.set_num_thread_indices(1);
            if (!context.init_instance_and_device(nullptr, 0, nullptr, 0))
                throw std::runtime_error("parallel-gs: Vulkan instance/device initialization failed");
            device.set_context(context);
            device.init_frame_contexts(8);
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(context.get_gpu(), &props);
            std::cerr << "[pgs] Vulkan device: " << props.deviceName << " (driver 0x" << std::hex << props.driverVersion
                      << ", API " << std::dec << VK_API_VERSION_MAJOR(props.apiVersion) << "."
                      << VK_API_VERSION_MINOR(props.apiVersion) << ")" << std::endl;
        }
    };

    class ParallelBackend final : public GSRasterBackend, private ParallelGS::SignalInterface
    {
        // All GSInterface/Device entry points are serialized, including presentation.
        mutable std::recursive_mutex mutex;
        std::mutex presentMutex;
        HeadlessDevice vk;
        mutable ParallelGS::GSInterface gs;
        GSRegisters &priv;
        struct Lock
        {
            std::lock_guard<std::recursive_mutex> guard;
            explicit Lock(std::recursive_mutex &m) : guard(m) { Util::register_thread_index(0); }
        };
        static bool perfEnabled() { static const bool enabled = std::getenv("BL3_GS_PERF") != nullptr; return enabled; }
        const ParallelGS::SuperSampling superSampling = superSamplingFromEnv();
        // paraLLEl-GS needs >= X4 (2x2 samples) to scan out at twice the resolution in each axis;
        // BL3_PGS_NO_HIRES_SCANOUT=1 keeps SSAA but scans out at native resolution (anti-aliased only).
        const bool highResolutionScanout =
            unsigned(superSampling) >= 4u && std::getenv("BL3_PGS_NO_HIRES_SCANOUT") == nullptr;
        uint32_t lastScanoutWidth = 0, lastScanoutHeight = 0;
        bool lastScanoutHighRes = false;
        uint64_t bitblt = 0, trxreg = 0;
        GSTransferSnapshot transfer;
        size_t transferBytes = 0, uploadedBytes = 0;
        std::array<uint8_t, 8> uploadTail{};
        size_t uploadTailSize = 0;
        std::array<uint8_t, 16> fifoTail{};
        size_t fifoOffset = 16;
        mutable uint64_t readbacks = 0; // VRAM maps and LOCAL->HOST transfers (not scanout readbacks)
        uint64_t presents = 0;
        uint64_t gifNs = 0, rawNs = 0, clearNs = 0, scanoutNs = 0;
        uint64_t vsyncNs = 0, fenceWaitNs = 0, cpuCopyNs = 0;
        uint64_t finishNs = 0, finishFlushNs = 0, finishIdleNs = 0, finishes = 0;
        uint64_t gifPackets = 0, rawWrites = 0, clears = 0;
        Vulkan::BufferHandle readbackBuffer;
        // Optional one-frame-delayed readback ring. Each slot retains its own staging
        // buffer and fence until the transfer is known to be complete.
        struct ReadbackSlot
        {
            Vulkan::BufferHandle buffer;
            Vulkan::Fence fence;
            uint32_t width = 0, height = 0, displayFbp = 0;
            bool pending = false;
        };
        std::array<ReadbackSlot, 3> readbackRing{};
        uint64_t readbackSubmissions = 0;
        mutable uint64_t gifTraceSeen = 0;

        void traceGifPath(uint32_t path, const uint8_t *data, size_t size,
                          const ParallelGS::GIFPath &before,
                          const ParallelGS::GIFPath &after) const
        {
            const char *tracePath = BL3_CACHED_ENV("BL3_GIF_PATH_TRACE");
            if (!tracePath || !*tracePath)
                return;
            const char *armPath = BL3_CACHED_ENV("BL3_GIF_CAPTURE_ARM_FILE");
            if (armPath && *armPath && !std::filesystem::exists(armPath))
                return;

            const auto pending = [](const ParallelGS::GIFPath &state) {
                return state.loop != state.tag.NLOOP;
            };
            const uint64_t traceIndex = gifTraceSeen++;
            if (traceIndex >= 128 && !pending(before) && !pending(after))
                return;

            std::ofstream out(tracePath, std::ios::app);
            if (!out)
                return;
            out << "{\"traceIndex\":" << traceIndex
                << ",\"submission\":" << gifPackets
                << ",\"path\":" << path
                << ",\"bytes\":" << size
                << ",\"firstLo\":\"0x" << std::hex << std::setw(16) << std::setfill('0') << word(data)
                << "\",\"firstHi\":\"0x" << std::setw(16) << word(data + 8) << std::dec
                << "\",\"before\":{\"nloop\":" << before.tag.NLOOP
                << ",\"loop\":" << before.loop
                << ",\"reg\":" << before.reg
                << ",\"flg\":" << before.tag.FLG
                << ",\"nreg\":" << before.tag.NREG
                << ",\"pending\":" << (pending(before) ? "true" : "false")
                << "},\"after\":{\"nloop\":" << after.tag.NLOOP
                << ",\"loop\":" << after.loop
                << ",\"reg\":" << after.reg
                << ",\"flg\":" << after.tag.FLG
                << ",\"nreg\":" << after.tag.NREG
                << ",\"pending\":" << (pending(after) ? "true" : "false")
                << "}}\n";
        }

        void observeRegister(uint8_t addr, uint64_t value)
        {
            if (addr == GS_REG_BITBLTBUF)
                bitblt = value;
            if (addr == GS_REG_TRXREG)
                trxreg = value;
            if (addr == GS_REG_TRXDIR)
            {
                transfer = {};
                transfer.direction = value & 3;
                transfer.totalPixels = uint32_t(trxreg & 0xfff) * uint32_t((trxreg >> 32) & 0xfff);
                unsigned psm = unsigned(bitblt >> (transfer.direction == 1 ? 24 : 56)) & 63;
                transferBytes = (size_t(transfer.totalPixels) * bitsPerPixel(psm) + 7) / 8;
                transfer.localToHostPendingBytes = transfer.direction == 1 ? transferBytes : 0;
                if (transfer.direction == 1 && transferBytes)
                    ++readbacks;
                transfer.copiedPixels = transfer.direction == 2 ? transfer.totalPixels : 0;
                uploadedBytes = uploadTailSize = 0;
                fifoOffset = fifoTail.size();
            }

            if (addr == GS_REG_HWREG)
                observeImage(8);
        }
        void observeImage(size_t bytes)
        {
            if (transfer.direction != 0)
                return;
            uploadedBytes = std::min(transferBytes, uploadedBytes + bytes);
            transfer.copiedPixels = std::min<size_t>(transfer.totalPixels, uploadedBytes * 8 / bitsPerPixel(unsigned(bitblt >> 56)));
            auto width = uint32_t(trxreg & 0xfff);
            if (width)
            {
                transfer.x = transfer.copiedPixels % width;
                transfer.y = transfer.copiedPixels / width;
            }
        }

        // Observe transfer boundaries only; the upstream decoder alone executes commands.
        // Start from upstream's saved PATH state, including packets split across DMA calls.
        void observeGIF(uint32_t path, const uint8_t *data, size_t size)
        {
            auto state = gs.get_gif_path(path);
            for (size_t offset = 0; offset < size;)
            {
                if (state.loop == state.tag.NLOOP)
                {
                    std::memcpy(&state.tag, data + offset, 16);
                    state.reg = state.loop = 0;
                    offset += 16;
                    continue;
                }
                unsigned nreg = state.tag.NREG ? state.tag.NREG : 16;
                if (state.tag.FLG >= 2)
                {
                    size_t count = std::min<size_t>(state.tag.NLOOP - state.loop, (size - offset) / 16);
                    observeImage(count * 16);
                    state.loop += uint32_t(count);
                    offset += count * 16;
                }
                else
                {
                    // Only packed A+D can address the transfer registers (>= 0x50).
                    const uint64_t descriptors = word(reinterpret_cast<const uint8_t *>(&state.tag) + 8);
                    if (state.tag.FLG == 0 && ((descriptors >> (state.reg * 4)) & 15) == 14)
                        observeRegister(uint8_t(word(data + offset + 8) & 127), word(data + offset));
                    unsigned count = state.tag.FLG == 0 ? 1 : 2;
                    while (count-- && state.loop < state.tag.NLOOP)
                        if (++state.reg == nreg)
                        {
                            state.reg = 0;
                            ++state.loop;
                        }
                    offset += 16;
                }
            }
        }

        bool on_signal(uint64_t value) override
        {
            auto mask = uint32_t(value >> 32);
            auto id = (uint32_t(priv.siglblid) & ~mask) | (uint32_t(value) & mask);
            priv.siglblid = (priv.siglblid & 0xffffffff00000000ull) | id;
            priv.csr.fetch_or(1);
            return false;
        }

        // Experimental: submit a fence on the presentation queue instead of
        // draining every queue on the device. Cross-queue ordering is not
        // guaranteed here, so this mode remains opt-in for validation only.
        void waitForFinish()
        {
            // All paraLLEl-GS work is submitted on the Generic queue (AsyncTransfer work is chained into it with
            // wait semaphores and flush_submit ends with a Generic submit_empty), so a fence submitted on that queue
            // after gs.flush() covers every relevant queue. BL3_FINISH_FENCE_EXPERIMENT=0 restores wait_idle().
            static const bool scopedFence = [] {
                const char *value = std::getenv("BL3_FINISH_FENCE_EXPERIMENT");
                return !value || std::strcmp(value, "0") != 0;
            }();
            if (!scopedFence)
            {
                vk.device.wait_idle();
                return;
            }
            auto cmd = vk.device.request_command_buffer();
            Vulkan::Fence fence;
            vk.device.submit(cmd, &fence);
            fence->wait();
        }

        // Early submission: paraLLEl-GS only records and submits the batched primitives at a flush, which the game
        // triggers with FINISH at the end of each frame. The GPU then shades the whole frame while the VU/EE wait on
        // that FINISH. Flushing every few milliseconds of emulated drawing lets the GPU shade the earlier part of the
        // frame while the VU is still producing the rest. A flush only ends the current batch and submits it (it is
        // what FINISH, LABEL and readbacks already do), so results do not change; FINISH still waits for all of it.
        // BL3_PGS_EARLY_FLUSH_US sets the interval in microseconds (off by default: 2, 8 and 16 ms all measured slower in the lobby).
        uint64_t lastFlushTicks = 0;
        static uint64_t nowNs()
        {
            return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count());
        }
        void maybeEarlyFlush()
        {
            static const uint64_t intervalTicks = [] {
                const char *value = std::getenv("BL3_PGS_EARLY_FLUSH_US");
                const long long us = value ? std::atoll(value) : 0;
                return us <= 0 ? uint64_t(0) : uint64_t(us) * 1000u;
            }();
            if (intervalTicks == 0)
                return;
            const uint64_t ticks = nowNs();
            if (lastFlushTicks == 0)
            {
                lastFlushTicks = ticks;
                return;
            }
            if (ticks - lastFlushTicks < intervalTicks)
                return;
            lastFlushTicks = ticks;
            gs.flush();
            ++earlyFlushes;
        }
        uint64_t earlyFlushes = 0;

        // CSR.FINISH is raised when the GS command stream reaches the FINISH register, after the batch is
        // flushed (submitted) in order. Waiting for the host GPU to complete it is not needed for anything the
        // guest can observe: map_vram_read and LOCAL->HOST transfers synchronize their own readbacks, and
        // scanout copies are queued behind this work on the same queue. Not waiting lets the GPU shade frame N
        // while the EE/VU1 build frame N+1 (as PCSX2's hardware renderers do). BL3_FINISH_WAIT_GPU=1 restores
        // the host GPU wait at every FINISH.
        static bool finishWaitsGpu()
        {
            static const bool wait = [] {
                const char *value = std::getenv("BL3_FINISH_WAIT_GPU");
                return value && value[0] == '1';
            }();
            return wait;
        }

        bool on_finish(uint64_t) override
        {
            if (!finishWaitsGpu())
            {
                const auto start = perfEnabled() ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                gs.flush();
                if (perfEnabled())
                {
                    const auto flushed = std::chrono::steady_clock::now();
                    finishFlushNs += std::chrono::duration_cast<std::chrono::nanoseconds>(flushed - start).count();
                    finishNs += std::chrono::duration_cast<std::chrono::nanoseconds>(flushed - start).count();
                    ++finishes;
                }
            }
            else if (perfEnabled())
            {
                const auto start = std::chrono::steady_clock::now();
                gs.flush();
                const auto flushed = std::chrono::steady_clock::now();
                waitForFinish();
                const auto idleDone = std::chrono::steady_clock::now();
                finishFlushNs += std::chrono::duration_cast<std::chrono::nanoseconds>(flushed - start).count();
                finishIdleNs += std::chrono::duration_cast<std::chrono::nanoseconds>(idleDone - flushed).count();
                finishNs += std::chrono::duration_cast<std::chrono::nanoseconds>(idleDone - start).count();
                ++finishes;
            }
            else
            {
                gs.flush();
                waitForFinish();
            }
            lastFlushTicks = nowNs();
            priv.csr.fetch_or(2);
            return false;
        }

        bool on_label(uint64_t value) override
        {
            auto mask = uint32_t(value >> 32);
            auto id = (uint32_t(priv.siglblid >> 32) & ~mask) | (uint32_t(value) & mask);
            priv.siglblid = (uint64_t(id) << 32) | uint32_t(priv.siglblid);
            return false;
        }


        // ------------------------------------------------------------ GS command thread (BL3_GS_THREAD)
        // GIF packets, raw register writes and IMAGE uploads are copied into a FIFO and executed in order on a
        // dedicated thread, so the VU1 worker (XGKICK) and the EE (PATH2/3) do not run paraLLEl-GS's CPU side
        // nor wait for FINISH's GPU fence. Everything that observes GS results drains the FIFO first: the
        // methods below, and PS2Memory::gsQueueDrain at CSR/SIGLBLID reads and writes, GS->host transfers,
        // sceGsSyncPath, direct HLE GS access and presentation latching. BL3_GS_THREAD=0 disables it.
        // Commands are packed one after another (header, payload padded to 16 bytes) into one buffer that the
        // command thread takes whole. A story frame has about 9,000 GIF packets, so waking the thread for each of
        // them costs more than it saves: it is woken every kWakeBytes, by a drain, or by its own short timeout.
        enum class CommandKind : uint32_t { Gif, Register, Image, Vif1Done };
        struct alignas(16) CommandHeader
        {
            CommandKind kind;
            uint32_t target; // GIF path or GS register
            uint32_t size;
            uint32_t reserved;
            uint64_t value;
            uint64_t reserved2;
        };
        static constexpr size_t kWakeBytes = 64u * 1024u;
        static constexpr size_t kMaxPendingBytes = 32u * 1024u * 1024u;
        static bool threadEnabled()
        {
            static const bool enabled = [] {
                // On by default. With commands handed over in batches the zones gain 11-24 % (Red Zone 34.5 -> 41
                // VSync/s); waking the thread for every packet used to cancel that gain. BL3_GS_THREAD=0: off.
                const char *value = std::getenv("BL3_GS_THREAD");
                return !(value && value[0] == '0');
            }();
            return enabled;
        }
        std::mutex queueMutex;
        std::condition_variable queueCv, idleCv;
        std::vector<uint8_t> pending;
        bool drainRequested = false;
        bool commandRunning = false, stopThread = false;
        std::thread commandThread;
        std::thread::id commandThreadId;
        inline static ParallelBackend *s_active = nullptr;

        void enqueue(CommandKind kind, uint32_t target, uint64_t value, const uint8_t *data, uint32_t size)
        {
            const CommandHeader header{kind, target, size, 0u, value, 0u};
            bool wake = false;
            {
                std::unique_lock<std::mutex> guard(queueMutex);
                if (pending.size() >= kMaxPendingBytes)
                    idleCv.wait(guard, [this] { return pending.size() < kMaxPendingBytes; });
                const size_t before = pending.size();
                const auto *bytes = reinterpret_cast<const uint8_t *>(&header);
                pending.insert(pending.end(), bytes, bytes + sizeof(header));
                if (size)
                {
                    pending.insert(pending.end(), data, data + size);
                    pending.resize((pending.size() + 15u) & ~size_t(15u));
                }
                wake = before < kWakeBytes && pending.size() >= kWakeBytes;
                if (kind == CommandKind::Vif1Done)
                    wake = drainRequested = true; // end of the frame's chain: no batching delay
            }
            if (wake)
                queueCv.notify_one();
        }

        void commandLoop()
        {
            std::vector<uint8_t> batch;
            for (;;)
            {
                {
                    std::unique_lock<std::mutex> guard(queueMutex);
                    batch.clear();
                    commandRunning = false;
                    if (pending.empty())
                    {
                        drainRequested = false;
                        idleCv.notify_all();
                    }
                    while (!stopThread && pending.size() < kWakeBytes && !(drainRequested && !pending.empty()))
                        if (queueCv.wait_for(guard, std::chrono::milliseconds(1)) == std::cv_status::timeout &&
                            !pending.empty())
                            break;
                    if (pending.empty() && stopThread)
                        return;
                    batch.swap(pending);
                    commandRunning = true;
                    idleCv.notify_all(); // room for a producer waiting at kMaxPendingBytes
                }
                for (size_t at = 0; at < batch.size();)
                {
                    CommandHeader header;
                    std::memcpy(&header, batch.data() + at, sizeof(header));
                    const uint8_t *data = batch.data() + at + sizeof(header);
                    at += sizeof(header) + ((size_t(header.size) + 15u) & ~size_t(15u));
                    try
                    {
                        switch (header.kind)
                        {
                        case CommandKind::Gif:
                            processGifNow(header.target, data, header.size);
                            break;
                        case CommandKind::Register:
                            writeRegisterRawNow(uint8_t(header.target), header.value);
                            break;
                        case CommandKind::Image:
                            uploadImageNow(data, header.size);
                            break;
                        case CommandKind::Vif1Done:
                            g_onVif1DmaConsumed();
                            break;
                        }
                    }
                    catch (const std::exception &error)
                    {
                        std::cerr << "[pgs:thread] command failed: " << error.what() << std::endl;
                    }
                }
            }
        }

        void drainQueue()
        {
            if (!commandThread.joinable() || std::this_thread::get_id() == commandThreadId)
                return;
            std::unique_lock<std::mutex> guard(queueMutex);
            while (!pending.empty() || commandRunning)
            {
                drainRequested = true;
                queueCv.notify_one();
                idleCv.wait(guard);
            }
        }

        static void drainActive()
        {
            if (s_active)
                s_active->drainQueue();
        }

        void startCommandThread()
        {
            if (!threadEnabled())
                return;
            commandThread = std::thread([this] { commandLoop(); });
            commandThreadId = commandThread.get_id();
            s_active = this;
            g_gsRasterQueueDrain = &ParallelBackend::drainActive;
            g_gsRaiseVif1AfterQueue = [] { s_active->enqueue(CommandKind::Vif1Done, 0u, 0u, nullptr, 0u); };
            std::cerr << "[pgs] GS command thread on (BL3_GS_THREAD=0 disables it)" << std::endl;
        }

        void stopCommandThread()
        {
            if (!commandThread.joinable())
                return;
            drainQueue();
            g_gsRasterQueueDrain = nullptr;
            g_gsRaiseVif1AfterQueue = nullptr;
            s_active = nullptr;
            {
                std::lock_guard<std::mutex> guard(queueMutex);
                stopThread = true;
            }
            queueCv.notify_all();
            commandThread.join();
        }

    public:
        void ProcessGIF(uint32_t path, const uint8_t *data, uint32_t size) override
        {
            if (path < 1 || path > 3 || size % 16)
                throw std::invalid_argument("parallel-gs: invalid GIF path or size");
            if (!data || !size)
                return;
            if (!commandThread.joinable())
                return processGifNow(path, data, size);
            enqueue(CommandKind::Gif, path, 0u, data, size);
        }

        void WriteRegisterRaw(uint8_t addr, uint64_t value) override
        {
            if (!commandThread.joinable())
                return writeRegisterRawNow(addr, value);
            enqueue(CommandKind::Register, addr, value, nullptr, 0u);
        }

        void UploadImage(const uint8_t *data, uint32_t size) override
        {
            if (!data)
                return;
            if (!commandThread.joinable())
                return uploadImageNow(data, size);
            enqueue(CommandKind::Image, 0u, 0u, data, size);
        }
    private:
    public:
        explicit ParallelBackend(GSRegisters &registers) : priv(registers)
        {
            Util::register_thread_index(0);
#ifdef _WIN32
            if (!std::getenv("PGS_SKIP_COMPILATION_TASKS"))
                _putenv_s("PGS_SKIP_COMPILATION_TASKS", "1");
#else
            setenv("PGS_SKIP_COMPILATION_TASKS", "1", 0);
#endif
            ParallelGS::GSOptions options{};
            options.super_sampling = superSampling;
            // Textures sampled from SSAA render targets keep their super-samples (render-to-texture effects).
            options.super_sampled_textures = std::getenv("BL3_PGS_SSAA_TEXTURES") != nullptr;
            if (!gs.init(&vk.device, options))
                throw std::runtime_error("parallel-gs: GS initialization failed; check Vulkan feature diagnostics above");
            if (std::getenv("BL3_PGS_BACKBUFFER_PROMOTION"))
            {
                // Scan out the source of an end-of-frame blit (e.g. 512->640 stretch or 32->16-bit
                // dither copy) so the high-resolution scanout keeps its SSAA detail. Not accurate.
                ParallelGS::Hacks hacks{};
                hacks.backbuffer_promotion = true;
                gs.set_hacks(hacks);
            }
            std::cerr << "[pgs] super-sampling requested X" << unsigned(superSampling)
                      << " (clamped to the GPU maximum) high_resolution_scanout="
                      << (highResolutionScanout ? 1 : 0)
                      << " ssaa_textures=" << (options.super_sampled_textures ? 1 : 0)
                      << " backbuffer_promotion=" << (std::getenv("BL3_PGS_BACKBUFFER_PROMOTION") ? 1 : 0)
                      << std::endl;
            gs.set_signal_interface(this);
            if (std::getenv("BL3_PGS_TIMESTAMPS"))
            {
                // Diagnostic: GPU time per paraLLEl-GS stage, appended to [pgs:perf] as gpu_*_ms.
                ParallelGS::DebugMode debug{};
                debug.timestamps = true;
                gs.set_debug_mode(debug);
            }
            startCommandThread();
        }

        ~ParallelBackend() override
        {
            stopCommandThread();
            Lock lock(mutex);
            gs.flush();
            vk.device.wait_idle();
        }

        bool UsesRawCommands() const override
        {
            return true;
        }

        void Initialize(uint8_t *vram, uint32_t size) override
        {
            drainQueue();
            Lock lock(mutex);
            if (!vram || size < VramSize)
                throw std::invalid_argument("parallel-gs requires 4 MiB initial VRAM");
            std::memcpy(gs.map_vram_write(0, VramSize), vram, VramSize);
            gs.end_vram_write(0, VramSize);
        }

        void Reset() override
        {
            drainQueue();
            Lock lock(mutex);
            gs.flush();
            vk.device.wait_idle();
            gs.reset_context_state();
            readbackRing = {};
            readbackSubmissions = 0;
            bitblt = trxreg = transferBytes = uploadedBytes = uploadTailSize = 0;
            fifoOffset = 16;
            transfer = {};
        }

        void processGifNow(uint32_t path, const uint8_t *data, uint32_t size)
        {
            Lock lock(mutex);
            if (!data || !size)
                return;
            // Two clock reads per GIF packet are expensive when thousands of
            // packets are submitted. Preserve them only for diagnostic runs.
            const bool measureGif = perfEnabled();
            const auto start = measureGif ? std::chrono::steady_clock::now()
                                          : std::chrono::steady_clock::time_point{};
            const auto stateBeforeReset = gs.get_gif_path(path);
            // The native runtime submits independently framed DMA buffers. Its CPU
            // decoder starts at a fresh GIFtag for every buffer, including buffers
            // whose final IMAGE tag advertises more qwords than the buffer holds.
            // Parallel-GS otherwise carries that unfinished tag into the next DMA
            // buffer and consumes its commands as image data.
            gs.get_gif_path(path) = {};
            observeGIF(path, data, size);
            gs.gif_transfer(path, data, size);
            traceGifPath(path, data, size, stateBeforeReset, gs.get_gif_path(path));
            maybeEarlyFlush();
            if (measureGif)
                gifNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - start).count();
            ++gifPackets;
        }

        void writeRegisterRawNow(uint8_t addr, uint64_t value)
        {
            Lock lock(mutex);
            const bool measure = perfEnabled();
            const auto start = measure ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point{};
            if (addr >= 128)
                return; // Reserved addresses never index upstream's 128-entry table.
            observeRegister(addr, value);
            // Compatibility aliases used by native stubs, not actual GIF registers.
            switch (addr)
            {
            case 0x59:
                priv.dispfb1 = value;
                return;
            case 0x5a:
                priv.display1 = value;
                return;
            case 0x5b:
                priv.dispfb2 = value;
                return;
            case 0x5c:
                priv.display2 = value;
                return;
            case 0x5f:
                priv.bgcolor = value;
                return;
            }
            gs.write_register(static_cast<ParallelGS::RegisterAddr>(addr), value);
            if (measure)
            {
                rawNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                             std::chrono::steady_clock::now() - start).count();
                ++rawWrites;
            }
        }

        void Submit(const GSPrimitiveBatch &) override
        {
            throw std::logic_error("parallel-gs received a CPU primitive batch");
        }

        void LoadClut(const GSTex0Reg &, const GSTexClutReg &) override
        {
        }

        void BeginTransfer(const GSTransferCommand &) override
        {
            throw std::logic_error("parallel-gs requires raw transfer registers");
        }

        void uploadImageNow(const uint8_t *data, uint32_t size)
        {
            Lock lock(mutex);
            if (!data || transfer.direction != 0)
                return;
            size = uint32_t(std::min<size_t>(size, transferBytes - uploadedBytes));
            observeImage(size);
            while (size)
            {
                auto n = std::min<size_t>(size, 8 - uploadTailSize);
                std::memcpy(uploadTail.data() + uploadTailSize, data, n);
                uploadTailSize += n;
                data += n;
                size -= uint32_t(n);
                if (uploadTailSize == 8 || (uploadedBytes == transferBytes && size == 0))
                {
                    std::fill(uploadTail.begin() + uploadTailSize, uploadTail.end(), 0);
                    gs.write_register(ParallelGS::RegisterAddr::HWREG, word(uploadTail.data()));
                    uploadTailSize = 0;
                }
            }
        }

        void Flush() override
        {
            drainQueue();
            Lock lock(mutex);
            gs.flush();
        }

        void TextureFlush() override
        {
            WriteRegisterRaw(GS_REG_TEXFLUSH, 0);
        }

        void Sync(GSSyncReason reason) override
        {
            drainQueue();
            Lock lock(mutex);
            if (reason == GSSyncReason::Finish)
            {
                gs.flush();
                waitForFinish();
            }
            else if (reason == GSSyncReason::Reset)
            {
                gs.flush();
                vk.device.wait_idle();
            }
            // map_vram_read and the upstream FIFO synchronize their own readbacks.
        }

        PresentationFrame Present(const GSPresentationRequest &request) override
        {
            std::lock_guard<std::mutex> presentLock(presentMutex);
            std::unique_lock<std::recursive_mutex> lock(mutex);
            presentLatchOwnsGs(); // the VU worker may go on: nothing runs on the GS until this lock is released
            Util::register_thread_index(0);
            const bool measure = perfEnabled();
            const auto start = measure ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point{};
            gs.flush();
            auto &p = gs.get_priv_register_state();
            p.qwords_lo[0] = request.pmode;
            // Our HLE SetGsCrt never writes SMODE1 (the CPU backend ignores it); without CMOD/LC paraLLEl-GS
            // rejects the video mode and scans out nothing. Default to NTSC analog (LC=32, CMOD=2) as PR #285's
            // configureGsCrt does for videoMode 2.
            p.qwords_lo[2] = priv.smode1 ? priv.smode1 : (32ull << 3) | (2ull << 13);
            p.qwords_lo[4] = request.smode2;
            p.qwords_lo[12] = priv.syncv;
            p.qwords_lo[14] = request.dispfb1;
            p.qwords_lo[16] = request.display1;
            p.qwords_lo[18] = request.dispfb2;
            p.qwords_lo[20] = request.display2;
            p.qwords_lo[28] = request.bgcolor;
            ParallelGS::VSyncInfo info{};
            info.phase = uint32_t(priv.csr.load() >> 13) & 1u;
            info.dst_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            info.dst_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
            info.dst_access = VK_ACCESS_2_TRANSFER_READ_BIT;
            info.crtc_offsets = true;
            // Full progressive frames instead of the bob/MAD deinterlacer, and no two-circuit
            // flicker-filter blend: sharper and steadier on a PC monitor.
            static const bool progressive = std::getenv("BL3_PGS_INTERLACED") == nullptr;
            static const bool antiBlur = progressive && std::getenv("BL3_PGS_NO_ANTIBLUR") == nullptr;
            info.force_progressive = progressive;
            info.anti_blur = antiBlur;
            // 2x width and height from the super-samples. paraLLEl-GS silently falls back to a native
            // scanout when it cannot (interlaced/deinterlaced output, EXTWRITE, < X4); the frame size
            // then simply changes and the host texture follows.
            info.high_resolution_scanout = highResolutionScanout && progressive;
            const auto vsyncStart = measure ? std::chrono::steady_clock::now()
                                            : std::chrono::steady_clock::time_point{};
            auto scanout = gs.vsync(info);
            if (measure)
                vsyncNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now() - vsyncStart).count();
            if (++presents % 600 == 0)
                std::cerr << "[pgs] presents=" << presents << " vram/fifo readbacks=" << readbacks << std::hex
                          << " pmode=" << request.pmode << " smode2=" << request.smode2 << " dispfb1=" << request.dispfb1
                          << " display1=" << request.display1 << " dispfb2=" << request.dispfb2
                          << " display2=" << request.display2 << std::dec << std::endl;
            if (!scanout.image)
            {
                if (measure && (presents <= 8u || presents % 10u == 0u))
                    std::cerr << "[pgs:perf] no scanout presents=" << presents
                              << " gif_packets=" << gifPackets
                              << " gif_ms=" << gifNs / 1e6
                              << " raw_writes=" << rawWrites << " raw_ms=" << rawNs / 1e6
                              << " clear_n=" << clears
                              << " clear_ms=" << clearNs / 1e6
                              << " readbacks=" << readbacks << '\n';
                return {};
            }

            // ponytail: synchronous scanout readback every present; GL interop (#285) replaces it for on-screen use.
            const auto &image = *scanout.image;
            const uint32_t w = image.get_width(), h = image.get_height();
            if (w != lastScanoutWidth || h != lastScanoutHeight || scanout.high_resolution_scanout != lastScanoutHighRes)
            {
                std::cerr << "[pgs] scanout " << w << "x" << h << " (internal " << scanout.internal_width << "x"
                          << scanout.internal_height << ", mode " << scanout.mode_width << "x" << scanout.mode_height
                          << ") high_resolution=" << (scanout.high_resolution_scanout ? 1 : 0) << std::endl;
                lastScanoutWidth = w;
                lastScanoutHeight = h;
                lastScanoutHighRes = scanout.high_resolution_scanout;
            }
            const VkDeviceSize bytes = VkDeviceSize(w) * h * 4;
            // The experimental ring submits frame N, then reads the completed N-1.
            // No frame resources are reused until their own fence has been waited.
            // BL3_PGS_READBACK_RING=1 opts in; the legacy synchronous path remains default.
            static const bool ringEnabled = std::getenv("BL3_PGS_READBACK_RING") != nullptr;
            // Depth 3 gives the GPU an additional frame of overlap; default remains depth 2.
            static const size_t ringDepth = std::getenv("BL3_PGS_READBACK_DEPTH") &&
                std::strcmp(std::getenv("BL3_PGS_READBACK_DEPTH"), "3") == 0 ? 3u : 2u;
            const size_t submitIndex = size_t(++readbackSubmissions % ringDepth);
            ReadbackSlot *submitSlot = ringEnabled ? &readbackRing[submitIndex] : nullptr;
            Vulkan::BufferHandle &destination = ringEnabled ? submitSlot->buffer : readbackBuffer;
            if (ringEnabled && submitSlot->pending)
                throw std::logic_error("parallel-gs readback ring slot reused before completion");
            if (!destination || destination->get_create_info().size < bytes)
            {
                Vulkan::BufferCreateInfo bi{};
                bi.size = bytes;
                bi.domain = Vulkan::BufferDomain::CachedHost;
                bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                destination = vk.device.create_buffer(bi);
            }
            auto cmd = vk.device.request_command_buffer();
            cmd->copy_image_to_buffer(*destination, image, 0, {0, 0, 0}, {w, h, 1}, 0, 0,
                                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1});
            cmd->barrier(VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
            Vulkan::Fence fence;
            vk.device.submit(cmd, &fence);
            if (ringEnabled)
            {
                submitSlot->fence = std::move(fence);
                submitSlot->width = w;
                submitSlot->height = h;
                submitSlot->displayFbp = uint32_t(request.dispfb1 & 511);
                submitSlot->pending = true;
                if (readbackSubmissions < ringDepth)
                    return {}; // Prime the ring; no completed older frame yet.
            }

            ReadbackSlot *readySlot = ringEnabled ? &readbackRing[(submitIndex + 1u) % ringDepth] : nullptr;
            Vulkan::Fence &readyFence = ringEnabled ? readySlot->fence : fence;
            Vulkan::BufferHandle &readyBuffer = ringEnabled ? readySlot->buffer : readbackBuffer;
            if (ringEnabled && !readySlot->pending)
                throw std::logic_error("parallel-gs readback ring has no pending frame");
            const auto fenceStart = measure ? std::chrono::steady_clock::now()
                                            : std::chrono::steady_clock::time_point{};
            lock.unlock();
            readyFence->wait();
            lock.lock();
            if (measure)
                fenceWaitNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now() - fenceStart).count();

            PresentationFrame frame;
            frame.width = ringEnabled ? readySlot->width : w;
            frame.height = ringEnabled ? readySlot->height : h;
            frame.rowPitch = frame.width * 4u; // copy_image_to_buffer with row_length 0: tightly packed
            const VkDeviceSize readyBytes = VkDeviceSize(frame.width) * frame.height * 4;
            const auto copyStart = measure ? std::chrono::steady_clock::now()
                                           : std::chrono::steady_clock::time_point{};
            const auto *mapped = static_cast<const uint8_t *>(
                vk.device.map_host_buffer(*readyBuffer, Vulkan::MEMORY_ACCESS_READ_BIT));
            frame.pixels.assign(mapped, mapped + readyBytes);
            vk.device.unmap_host_buffer(*readyBuffer, Vulkan::MEMORY_ACCESS_READ_BIT);
            frame.displayFbp = frame.sourceFbp =
                ringEnabled ? readySlot->displayFbp : uint32_t(request.dispfb1 & 511);
            if (measure)
                cpuCopyNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now() - copyStart).count();
            if (ringEnabled)
            {
                readySlot->fence = {};
                readySlot->pending = false;
            }
            if (measure)
                scanoutNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now() - start).count();
            if (measure && (presents <= 8u || presents % 10u == 0u))
                std::cerr << "[pgs:perf] presents=" << presents
                          << " gif_packets=" << gifPackets
                          << " gif_ms=" << gifNs / 1e6
                          << " raw_writes=" << rawWrites << " raw_ms=" << rawNs / 1e6
                          << " clear_n=" << clears
                          << " clear_ms=" << clearNs / 1e6
                          << " scanout_ms=" << scanoutNs / 1e6
                          << " vsync_ms=" << vsyncNs / 1e6
                          << " fence_wait_ms=" << fenceWaitNs / 1e6
                          << " cpu_copy_ms=" << cpuCopyNs / 1e6
                          << " finish_n=" << finishes << " finish_ms=" << finishNs / 1e6
                          << " finish_flush_ms=" << finishFlushNs / 1e6
                          << " finish_idle_ms=" << finishIdleNs / 1e6
                          << " early_flushes=" << earlyFlushes
                          << " readbacks=" << readbacks << '\n';
            if (measure && std::getenv("BL3_PGS_TIMESTAMPS") && presents % 10u == 0u)
            {
                static const char *const names[] = {"sync_host", "copy_vram", "palette", "tex_upload",
                                                    "tri_setup", "binning", "shading", "readback", "vsync"};
                auto stats = gs.consume_flush_stats();
                std::cerr << "[pgs:gpu] presents=" << presents;
                for (int i = 0; i < int(ParallelGS::TimestampType::Count); ++i)
                    std::cerr << " gpu_" << names[i] << "_ms="
                              << gs.get_accumulated_timestamps(ParallelGS::TimestampType(i)) * 1e3;
                std::cerr << " prims=" << stats.num_primitives << " rps=" << stats.num_render_passes
                          << " copies=" << stats.num_copies << " palettes=" << stats.num_palette_updates << '\n';
            }
            return frame;
        }

        uint32_t ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const override
        {
            const_cast<ParallelBackend *>(this)->drainQueue();
            Lock lock(mutex);
            auto *mapped = const_cast<uint8_t *>(static_cast<const uint8_t *>(gs.map_vram_read(0, VramSize)));
            ++readbacks;
            return pixelAccess(psm).read(mapped, base, bw, x, y);
        }

        void WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value) override
        {
            drainQueue();
            Lock lock(mutex);
            gs.map_vram_read(0, VramSize); // Preserve untouched pixels and packed-format lanes.
            auto *mapped = static_cast<uint8_t *>(gs.map_vram_write(0, VramSize));
            ++readbacks;
            pixelAccess(psm).write(mapped, base, bw, x, y, value);
            gs.end_vram_write(0, VramSize);
        }

        void SnapshotVram(std::vector<uint8_t> &out) const override
        {
            const_cast<ParallelBackend *>(this)->drainQueue();
            Lock lock(mutex);
            auto *mapped = static_cast<const uint8_t *>(gs.map_vram_read(0, VramSize));
            ++readbacks;
            out.assign(mapped, mapped + VramSize);
        }

        bool ClearFramebuffer(const GSContext &context, uint32_t rgba) override
        {
            drainQueue();
            Lock lock(mutex);
            const bool measure = perfEnabled();
            const auto start = measure ? std::chrono::steady_clock::now()
                                       : std::chrono::steady_clock::time_point{};
            // Map only the pages of the cleared frame: end_vram_write drops the super-samples and the
            // texture-cache entries of every mapped page, so a whole-VRAM map after sceGsSwapDBuff would
            // wipe the SSAA data of the front buffer right before it is scanned out (pixelated
            // high-resolution scanout) and re-upload 4 MiB. BL3_PGS_FULL_CLEAR=1 restores the old map.
            static const bool fullClear = std::getenv("BL3_PGS_FULL_CLEAR") != nullptr;
            size_t offset = 0, size = VramSize;
            if (fullClear || !framebufferPageRange(context, offset, size))
            {
                offset = 0;
                size = VramSize;
            }
            gs.map_vram_read(offset, size);
            // map_vram_write returns base + offset; the CPU clear addresses VRAM from its base.
            auto *mapped = static_cast<uint8_t *>(gs.map_vram_write(offset, size)) - offset;
            GSCpuBackend clearBackend;
            clearBackend.Initialize(mapped, static_cast<uint32_t>(VramSize));
            const bool result = clearBackend.ClearFramebuffer(context, rgba);
            gs.end_vram_write(offset, size);
            ++readbacks;
            if (measure)
            {
                clearNs += std::chrono::duration_cast<std::chrono::nanoseconds>(
                               std::chrono::steady_clock::now() - start).count();
                ++clears;
            }
            return result;
        }

        uint32_t ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes) override
        {
            drainQueue();
            Lock lock(mutex);
            if (!dst)
                return 0;
            auto count = uint32_t(std::min<size_t>(maxBytes, transfer.localToHostPendingBytes));
            for (uint32_t i = 0; i < count; ++i)
            {
                if (fifoOffset == 16)
                {
                    gs.read_transfer_fifo(fifoTail.data(), 1);
                    fifoOffset = 0;
                }
                dst[i] = fifoTail[fifoOffset++];
            }
            transfer.localToHostPendingBytes -= count;
            return count;
        }

        GSTransferSnapshot GetTransferSnapshot() const override
        {
            const_cast<ParallelBackend *>(this)->drainQueue();
            Lock lock(mutex);
            return transfer;
        }
    };
}

std::unique_ptr<GSRasterBackend> CreateParallelGSBackend(GSRegisters &registers)
{
    return std::make_unique<ParallelBackend>(registers);
}
