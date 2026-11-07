#include "ps2_runtime.h"
#include "Syscalls/System.h"
#include "ps2_runtime_macros.h"
#include "ps2_stubs.h"
#include "runtime/ee_scheduler.h"
#include <exception>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <cctype>
#include <thread>
#include "Stubs/Pad.h"

// Diagnostic input uses the existing PAD override; normal launches retain physical input.
static std::jthread startDiagnosticInput() {
    const char* path = std::getenv("BL3_INPUT_FILE");
    if (!path) return {};
    return std::jthread([path = std::string(path)](std::stop_token stop) {
        unsigned previous = 0x10000u;
        while (!stop.stop_requested()) {
            std::ifstream input(path);
            unsigned buttons;
            if (input >> std::hex >> buttons && buttons <= 0xffffu) {
                ps2_stubs::setPadOverrideState(static_cast<uint16_t>(buttons), 128, 128, 128, 128);
                if (previous != buttons) {
                    std::fprintf(stderr, "[pad-replay] buttons=0x%04x\n", buttons);
                    previous = buttons;
                }
            } else {
                ps2_stubs::clearPadOverrideState();
                previous = 0x10000u;
            }
            input.close();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ps2_stubs::clearPadOverrideState();
    });
}
void initializeOriginalSpu2();
void shutdownOriginalSpu2();
void FUN_00146290_0x146290(uint8_t*, R5900Context*, PS2Runtime*);
// Complete body recovered from the older full generation (0x265810-0x2659D0).
void sub_00265810_0x265810(uint8_t*, R5900Context*, PS2Runtime*);
#define BL3_FLOW(Address, Symbol) void Symbol(uint8_t*, R5900Context*, PS2Runtime*);
#include "flow_bindings.inc"
#undef BL3_FLOW

struct FlowBinding { uint32_t address; PS2Runtime::RecompiledFunction function; };
static constexpr FlowBinding flowBindings[] = {
#define BL3_FLOW(Address, Symbol) {Address, Symbol},
#include "flow_bindings.inc"
#undef BL3_FLOW
};
static void installFlowBindings(PS2Runtime& runtime) {
    for (const auto& binding : flowBindings)
        runtime.replaceFunction(binding.address, binding.function);
}

static void installSceneStateBindings(PS2Runtime& runtime) {
    // Preserve the complete original body and every scheduler resume address.
    for (uint32_t pc : {0x265810u, 0x265828u, 0x26585cu, 0x265890u,
                       0x26589cu, 0x2658b4u, 0x2658c0u, 0x2658c8u,
                       0x2658e0u, 0x265910u, 0x26593cu, 0x26594cu,
                       0x265984u, 0x2659a0u, 0x2659acu})
        runtime.replaceFunction(pc, sub_00265810_0x265810);
}

void FUN_00140060_0x140060(uint8_t*, R5900Context*, PS2Runtime*);
void FUN_001400d0_0x1400d0(uint8_t*, R5900Context*, PS2Runtime*);
static void traceCallbackInit(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    if (std::getenv("BL3_TRACE") && GPR_U32(context, 4) == 0x36f15cu)
        std::cerr << "[native:callback-init] buffer=0x" << std::hex << GPR_U32(context, 5)
                  << " count=" << GPR_U32(context, 6) << " caller=0x" << GPR_U32(context, 31) << std::dec << '\n';
    FUN_001400d0_0x1400d0(ram, context, host);
}
static void traceCallbackList(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    if (std::getenv("BL3_TRACE")) {
        const uint32_t object = GPR_U32(context, 4), slot = GPR_U32(context, 5) & 0xffffu;
        uint32_t base = 0, head = 0;
        std::memcpy(&base, getMemPtr(ram, object), 4);
        std::memcpy(&head, getMemPtr(ram, base + slot * 16 + 8), 4);
        if (head && ((head & 3) || head < 0x100000u || head >= PS2_RAM_SIZE))
            std::cerr << "[native:callbacks] object=0x" << std::hex << object << " base=0x" << base
                      << " head=0x" << head << std::dec << " slot=" << slot << '\n';
        if (head && ((head & 3) || head < 0x100000u || head >= PS2_RAM_SIZE))
            if (const char* path = std::getenv("BL3_EVENT_DUMP")) {
                std::ofstream dump(path, std::ios::binary);
                dump.write(reinterpret_cast<const char*>(ram), PS2_RAM_SIZE);
            }
    }
    FUN_00140060_0x140060(ram, context, host);
}

template<PS2Runtime::RecompiledFunction Service>
static void sdkService(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    Service(ram, context, host);
    if constexpr (Service == ps2_stubs::sceMcGetInfo || Service == ps2_stubs::sceMcSync || Service == ps2_stubs::sceMcGetDir) {
        if (std::getenv("BL3_TRACE")) {
            static unsigned calls = 0;
            if (calls++ < 16u || calls % 256u == 0u)
                std::fprintf(stderr, "[mc-transition] service=%s return=%d a0=0x%x a1=0x%x a2=0x%x\n",
                    Service == ps2_stubs::sceMcGetInfo ? "GetInfo" : Service == ps2_stubs::sceMcSync ? "Sync" : "GetDir",
                    static_cast<int32_t>(GPR_U32(context,2)),GPR_U32(context,4),GPR_U32(context,5),GPR_U32(context,6));
        }
    }
}

static void gameEndOfHeap(uint8_t*, R5900Context* context, PS2Runtime* host) {
    // entry reserves a 0x40000 stack below 32 MiB; 13c820 requests
    // 0x1b12700 bytes from sbrk(0x49d900), plus malloc metadata.
    // Host SDK scratch must not share that game's untracked malloc arena.
    constexpr uint32_t gameLimit = 0x01fc0000u;
    if (host->guestHeapBase() != gameLimit)
        host->configureGuestHeap(gameLimit, 0x01fd0000u);
    SET_GPR_U32(context, 2, gameLimit);
    context->pc = GPR_U32(context, 31);
}

static void registerRpc(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    // This EE SDK passes arguments 5..7 in t0..t2, not in the o32 stack slots.
    const uint32_t scratch = host->guestMalloc(32u, 16u);
    if (!scratch) throw std::runtime_error("SIF RPC registration scratch exhausted");
    R5900Context call = *context;
    R5900Context* callContext = &call;
    SET_GPR_U32(&call, 29, scratch);
    for (unsigned i = 0; i < 3; ++i) {
        const uint32_t value = GPR_U32(context, 8 + i);
        std::memcpy(getMemPtr(ram, scratch + 16u + i * 4u), &value, 4);
    }
    ps2_stubs::sceSifRegisterRpc(ram, &call, host);
    SET_GPR_U32(context, 2, GPR_U32(callContext, 2));
    if (std::getenv("BL3_RPC_AUDIT"))
        std::cerr << "[rpc-audit] registered sid=0x" << std::hex << GPR_U32(context, 5)
                  << " handler=0x" << GPR_U32(context, 6) << std::dec << '\n';
    context->pc = GPR_U32(context, 31);
    host->guestFree(scratch);
}

// This SDK's private load-module entry additionally returns the IRX start result through a3.
static void loadModule(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    const auto resultAddress = GPR_U32(context, 7);
    const auto argumentSize = GPR_U32(context, 5);
    std::string path;
    for (uint32_t i = 0; i < 1024; ++i) {
        const auto byte = *getMemPtr(ram, GPR_U32(context, 4) + i);
        if (!byte) break;
        path.push_back(static_cast<char>(byte));
    }
    ps2x::iop::ModuleLoadResult result;
    if (!path.empty() && path.size() < 1024 && argumentSize <= 65536) {
        std::vector<uint8_t> arguments(argumentSize);
        for (uint32_t i = 0; i < argumentSize; ++i)
            arguments[i] = *getMemPtr(ram, GPR_U32(context, 6) + i);
        result = host->loadIopModule(path, arguments.data(), argumentSize);
    }
    if (resultAddress)
        std::memcpy(getMemPtr(ram, resultAddress), &result.startResult, sizeof(result.startResult));
    SET_GPR_S32(context, 2, result.handled ? result.moduleId : -1);
    context->pc = GPR_U32(context, 31);
    std::cerr << "[native:module] " << path << " id=" << result.moduleId
              << " start=" << result.startResult << '\n';
}

static void layerSearchFile(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    context->pc = GPR_U32(context, 31);
    // This disc has one layer. Its SDK returns a 36-byte extended sceCdlFILE.
    if (GPR_U32(context, 6) != 0) {
        std::cerr << "[native:disc] Unsupported nonzero disc layer\n";
        SET_GPR_S32(context, 2, 0);
        return;
    }
    const auto destination = GPR_U32(context, 4);
    ps2_stubs::sceCdSearchFile(ram, context, host);
    if (GPR_U32(context, 2)) {
        const uint32_t flags = 0;
        std::memcpy(getMemPtr(ram, destination + 32), &flags, sizeof(flags));
    }
}

static uint32_t discCallback = 0;
static void setDiscCallback(uint8_t*, R5900Context* context, PS2Runtime*) {
    const uint32_t previous = discCallback;
    discCallback = GPR_U32(context, 4);
    SET_GPR_U32(context, 2, previous);
    context->pc = GPR_U32(context, 31);
    std::cerr << "[native:disc] callback=0x" << std::hex << discCallback << std::dec << '\n';
}

static void readDisc(uint8_t* ram, R5900Context* context, PS2Runtime* host) {
    const auto sector = GPR_U32(context, 4), count = GPR_U32(context, 5);
    context->pc = GPR_U32(context, 31);
    ps2_stubs::sceCdRead(ram, context, host);
    static unsigned traces = 0;
    if (traces++ < 24)
        std::cerr << "[native:disc] read sector=" << sector << " count=" << count
                  << " accepted=" << GPR_U32(context, 2) << '\n';
    if (!GPR_U32(context, 2) || !discCallback) return;
    // The host read is synchronous; deliver the SDK's Read completion before the caller waits.
    GuestInvocation invocation{};
    invocation.kind = GuestInvocationKind::HleCall;
    invocation.context = *context;
    invocation.context.pc = discCallback;
    SET_GPR_U32(&invocation.context, 4, 1u);
    SET_GPR_U32(&invocation.context, 29, host->eeScheduler().invocationStackTop());
    SET_GPR_U32(&invocation.context, 31, 0u);
    host->eeScheduler().invokeCurrent(std::move(invocation));
}

static int testInterruptMask() {
    auto ownedRuntime = std::make_unique<PS2Runtime>();
    auto& runtime = *ownedRuntime;
    installFlowBindings(runtime);
    installSceneStateBindings(runtime);
    for (const auto& binding : flowBindings)
        if (!runtime.hasFunction(binding.address))
            throw std::runtime_error("Recovered guest entry is not registered: " + std::to_string(binding.address));
    for (uint32_t entry : {0x156520u, 0x235f40u, 0x2562d0u, 0x145d3cu, 0x146284u, 0x23be38u,
                           0x199060u, 0x199070u, 0x199078u, 0x199084u,
                           0x1c7760u, 0x1c7778u, 0x1c7784u, 0x265810u, 0x265984u,
                           0x26cad0u, 0x26cb10u, 0x26cd70u, 0x26cde0u, 0x277ac4u})
        if (!runtime.hasFunction(entry)) throw std::runtime_error("Original startup worker/callback/fragment entry is not registered");
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    R5900Context context{};
    auto& scheduler = runtime.eeScheduler();
    scheduler.bindMainContextForSyscall(context, ram.data());
    for (bool dmac : {false, true}) {
        // The scheduler starts with all causes enabled, matching its normal reset path.
        if (scheduler.setIrqCauseEnabled(dmac, 2, false) != 1 ||
            scheduler.setIrqCauseEnabled(dmac, 2, false) != 0 ||
            scheduler.setIrqCauseEnabled(dmac, 2, true) != 1 ||
            scheduler.setIrqCauseEnabled(dmac, 2, true) != 0 ||
            scheduler.setIrqCauseEnabled(dmac, 32, true) != -1)
            throw std::runtime_error("Interrupt mask transition test failed");
        const int restore = scheduler.setIrqCauseEnabled(dmac, 2, false);
        if (restore != 1 || scheduler.setIrqCauseEnabled(dmac, 2, restore != 0) != 1)
            throw std::runtime_error("Nested interrupt restore test failed");
    }
    const int semaphore = scheduler.createSemaphore(0, 1, 0, 0);
    auto* testContext = &context;
    {
        const auto savedPaths = PS2Runtime::getIoPaths();
        auto testPaths = savedPaths;
        testPaths.mcRoot = std::filesystem::temp_directory_path() /
            ("bl3-mc-create-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!std::filesystem::create_directory(testPaths.mcRoot))
            throw std::runtime_error("Cannot isolate memory card self-check");
        PS2Runtime::setIoPaths(testPaths);
        ps2_stubs::sceMcInit(ram.data(), testContext, &runtime);
        std::memcpy(ram.data() + 0x1000, "/create-test", 13);
        const auto file = testPaths.mcRoot / "create-test";
        for (int pass = 0; pass < 2; ++pass) {
            SET_GPR_U32(testContext, 4, 0);
            SET_GPR_U32(testContext, 5, 0);
            SET_GPR_U32(testContext, 6, 0x1000);
            SET_GPR_U32(testContext, 7, 0x200);
            ps2_stubs::sceMcOpen(ram.data(), testContext, &runtime);
            SET_GPR_U32(testContext, 5, 0x1100);
            SET_GPR_U32(testContext, 6, 0x1104);
            ps2_stubs::sceMcSync(ram.data(), testContext, &runtime);
            int32_t fd;
            std::memcpy(&fd, ram.data() + 0x1104, 4);
            if (fd < 0) throw std::runtime_error("libmc O_CREAT without access bits failed");
            SET_GPR_U32(testContext, 4, fd);
            ps2_stubs::sceMcClose(ram.data(), testContext, &runtime);
            if (!pass) std::ofstream(file, std::ios::binary) << "keep";
            else if (std::filesystem::file_size(file) != 4)
                throw std::runtime_error("libmc O_CREAT truncated existing save");
        }
        ps2_stubs::sceMcEnd(ram.data(), testContext, &runtime);
        PS2Runtime::setIoPaths(savedPaths);
        std::filesystem::remove(file);
        std::filesystem::remove(testPaths.mcRoot);
    }
    SET_GPR_U32(testContext, 4, semaphore);
    SET_GPR_U32(testContext, 5, 0x100u);
    ps2_syscalls::ReferSemaStatus(ram.data(), &context, &runtime);
    uint32_t status[2]{};
    std::memcpy(status, ram.data() + 0x100, sizeof(status));
    if (GPR_U32(testContext, 2) != static_cast<uint32_t>(semaphore) || status[0] != 0 || status[1] != 1)
        throw std::runtime_error("Semaphore status identity/count test failed");
    for (uint32_t port = 0; port < 2; ++port)
        for (uint32_t slot = 0; slot < 4; ++slot) {
            SET_GPR_U32(testContext, 4, port);
            SET_GPR_U32(testContext, 5, slot);
            SET_GPR_U32(testContext, 6, 0x200 + (port * 4 + slot) * 256);
            ps2_stubs::scePadPortOpen(ram.data(), testContext, &runtime);
            if (GPR_U32(testContext, 2) != 1) throw std::runtime_error("Multitap slot open failed");
        }
    SET_GPR_U32(testContext, 4, 0);
    SET_GPR_U32(testContext, 5, 0);
    ps2_stubs::scePadGetDmaStr(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 0x200) throw std::runtime_error("Multitap slots share DMA state");
    SET_GPR_U32(testContext, 6, 4);
    SET_GPR_U32(testContext, 7, static_cast<uint32_t>(-1));
    ps2_stubs::scePadInfoMode(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 2) throw std::runtime_error("Pad capability table must expose digital and analog");
    SET_GPR_U32(testContext, 7, 1);
    ps2_stubs::scePadInfoMode(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 7) throw std::runtime_error("Pad analog capability must exist before mode negotiation");
    ps2_stubs::scePadGetState(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 0) throw std::runtime_error("No host sample must report disconnected");
    SET_GPR_U32(testContext, 6, 1);
    ps2_stubs::scePadSetMainMode(ram.data(), testContext, nullptr);
    ps2_stubs::scePadEnterPressMode(ram.data(), testContext, nullptr);
    SET_GPR_U32(testContext, 6, 0x1000);
    ps2_stubs::scePadRead(ram.data(), testContext, nullptr);
    if (GPR_U32(testContext, 2) != 1 || ram[0x1001] != 0x79)
        throw std::runtime_error("DS2 pressure reads must identify the 18-byte payload as 0x79");
    SET_GPR_U32(testContext, 5, 4);
    ps2_stubs::scePadPortOpen(ram.data(), testContext, &runtime);
    if (GPR_U32(testContext, 2) != 0) throw std::runtime_error("Invalid multitap slot accepted");
    auto& memory = runtime.memory();
    if (!memory.initialize()) throw std::runtime_error("VIF test memory initialization failed");
    std::vector<std::vector<uint8_t>> gifPackets;
    memory.setGifPacketCallback([&](const uint8_t* bytes, uint32_t size) {
        gifPackets.emplace_back(bytes, bytes + size);
    });
    std::vector<uint8_t> vif;
    auto append = [&](uint64_t value, size_t size) {
        const auto offset = vif.size();
        vif.resize(offset + size);
        std::memcpy(vif.data() + offset, &value, size);
    };
    append(0x50000001u, 4); // DIRECT: an IMAGE tag whose payload follows in a later DIRECT.
    append((2ull << 58) | 0x8002u, 8);
    append(0, 8);
    append(0, 4); // A VIF NOP must not be mistaken for pixel data.
    append(0x51000002u, 4);
    const size_t pixels = vif.size();
    for (unsigned i = 0; i < 32; ++i) vif.push_back(static_cast<uint8_t>(0x80 + i));
    append(0x50000002u, 4);
    append(0x1000000000008001ull, 8);
    append(0xe, 8);
    append(0, 8);
    append(0x61, 8); // GS FINISH after the image must survive VIF decoding.
    memory.processVIF1Data(vif.data(), static_cast<uint32_t>(vif.size()));
    if (gifPackets.size() != 3 || gifPackets[1].size() != 48 || gifPackets[2].size() != 32 ||
        std::memcmp(gifPackets[1].data() + 16, vif.data() + pixels, 32) || gifPackets[2][24] != 0x61)
        throw std::runtime_error("VIF DIRECT image continuation/FINISH regression test failed");
    // END tags keep TADR, advance MADR and signal one completion even without payload.
    memory.consumeCompletedDmacCauses();
    for (uint32_t qwc : {0u, 1u}) {
        memory.write32(0x8000u, 0x70000000u | qwc);
        for (uint32_t at = 0x8004u; at < 0x8020u; at += 4u) memory.write32(at, 0u);
        memory.write32(0x10009030u, 0x8000u);
        memory.write32(0x10009020u, 0u);
        memory.write32(0x10009000u, 0x105u);
        const auto causes = memory.consumeCompletedDmacCauses();
        if (memory.m_ioRegisters[0x10009000u] & 0x100u ||
            memory.read32(0x10009030u) != 0x8000u ||
            memory.read32(0x10009010u) != 0x8010u + qwc * 16u ||
            !(memory.read32(0x1000e010u) & 2u) || causes != std::vector<uint32_t>{1u})
            throw std::runtime_error("VIF1 END chain completion/register/interrupt test failed");
    }
    // The first story frame contains 10,621 tags. Its completion must wake the VIF1 worker.
    constexpr uint32_t chainStart = 0x10000u;
    constexpr uint32_t chainEnd = chainStart + (10621u - 1u) * 16u;
    for (uint32_t tag = chainStart; tag < chainEnd; tag += 16u)
        memory.write32(tag, 0x10000000u); // CNT with no payload.
    memory.write32(chainEnd, 0x70000000u);
    memory.write32(0x1000e010u, 2u);
    memory.write32(0x10009030u, chainStart);
    memory.write32(0x10009000u, 0x1c5u);
    if ((memory.read32(0x10009000u) & 0x100u) ||
        memory.read32(0x10009030u) != chainEnd ||
        !(memory.read32(0x1000e010u) & 2u) ||
        memory.consumeCompletedDmacCauses() != std::vector<uint32_t>{1u})
        throw std::runtime_error("Long VIF1 DMA chain did not complete");
    memory.m_ioRegisters[0x10009000u] = 0x100u;
    if (memory.read32(0x10009000u) != 0x100u || memory.read32(0x10009000u) != 0x100u)
        throw std::runtime_error("Reading VIF1 CHCR must not finish DMA");
    memory.m_ioRegisters[0x10009000u] = 0;
    std::cout << "Kernel/PAD/VIF continuation, DMA END and 10,621-tag VIF1 checks passed.\n";
    return 0;
}

// Development builds pass the extracted game's ELF; packaged builds use data/ beside the executable.
int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--test-interrupts") return testInterruptMask();
        const auto executable = std::filesystem::absolute(argv[0]);
        const auto data = executable.parent_path() / "data";
        std::filesystem::path project;
        for (auto parent = executable.parent_path(); !parent.empty(); parent = parent.parent_path()) {
            if (std::filesystem::is_regular_file(parent / "BombermanLand3JPN.iso") &&
                std::filesystem::is_regular_file(parent / "work/original/SLPM_626.43")) { project = parent; break; }
            if (parent == parent.parent_path()) break;
        }
        const auto elf = argc > 1 ? std::filesystem::absolute(argv[1]) :
            (!project.empty() ? project / "work/original/SLPM_626.43" : data / "SLPM_626.43");
        const auto disc = argc > 2 ? std::filesystem::absolute(argv[2]) :
            (!project.empty() ? project / "BombermanLand3JPN.iso" : std::filesystem::path{});
        if (disc.empty() || !std::filesystem::is_regular_file(disc))
            throw std::runtime_error("No se encuentra la ISO japonesa original. Use Lanzar Bomberman Land 3.cmd.");
        auto paths = PS2Runtime::getIoPaths();
        paths.cdImage = disc;
        paths.mcRoot = executable.parent_path() / "saves";
        PS2Runtime::setIoPaths(paths);
        std::cerr << "[native:launch] exe=" << executable << " elf=" << elf << " iso=" << disc << '\n';
        if (!std::filesystem::is_regular_file(elf)) {
            std::cerr << "No se encuentran los datos de Bomberman Land 3: " << elf << '\n';
            return 2;
        }
        PS2Runtime runtime;
        runtime.setMissingFunctionPolicy(PS2Runtime::MissingFunctionPolicy::Stop);
        if (!runtime.initialize("Bomberman Land 3 - Desarrollo")) {
            std::cerr << "No se pudo iniciar gráficos o audio.\n";
            return 3;
        }
        initializeOriginalSpu2();
        if (!runtime.loadELF(elf.string())) {
            std::cerr << "No se pudieron cargar los datos del juego.\n";
            return 4;
        }
        std::string initialName = elf.filename().string();
        for (char& c : initialName) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (initialName != "BATTLES.ELF") {
        runtime.replaceFunction(0x00109080u, gameEndOfHeap);
        runtime.replaceFunction(0x001073e8u, sdkService<ps2_stubs::sceMpegIsEnd>);
        // Exact missing eight-byte original function, generated with ps2xRecomp.
        runtime.replaceFunction(0x00146290u, FUN_00146290_0x146290);
        // Scene-state function reached through the object vtable at 0x149794. The
        // code-range export split it into fragments, so the complete recovered body
        // is registered explicitly.
        installFlowBindings(runtime);
        installSceneStateBindings(runtime);
        // This SDK installs these address-taken helpers using SetSyscall(0x83/0x5a).
        // Their original bodies implement the same word search and copy services.
        runtime.replaceFunction(0x00111dd0u, [](uint8_t* ram, R5900Context* context, PS2Runtime* host) {
            ps2_syscalls::FindAddress(ram, context, host);
            context->pc = GPR_U32(context, 31);
        });
        runtime.replaceFunction(0x00111d98u, [](uint8_t* ram, R5900Context* context, PS2Runtime* host) {
            ps2_syscalls::Copy(ram, context, host);
            context->pc = GPR_U32(context, 31);
        });
        // Verified SDK signatures use the host's SIF/RPC transport rather than polling physical IOP flags.
        runtime.replaceFunction(0x0010b218u, sdkService<ps2_stubs::sceSifInitCmd>);
        runtime.replaceFunction(0x0010b498u, sdkService<ps2_stubs::sceSifExitCmd>);
        runtime.replaceFunction(0x0010b690u, sdkService<ps2_stubs::sceSifSendCmd>);
        runtime.replaceFunction(0x0010b8e8u, sdkService<ps2_stubs::sceSifInitRpc>);
        runtime.replaceFunction(0x0010bd00u, sdkService<ps2_stubs::sceSifGetOtherData>);
        runtime.replaceFunction(0x0010bf58u, sdkService<ps2_stubs::sceSifBindRpc>);
        runtime.replaceFunction(0x0010c128u, sdkService<ps2_syscalls::sceSifCallRpc>);
        runtime.replaceFunction(0x0010c318u, sdkService<ps2_stubs::sceSifCheckStatRpc>);
        runtime.replaceFunction(0x0010c358u, sdkService<ps2_stubs::sceSifSetRpcQueue>);
        runtime.replaceFunction(0x0010c3f0u, registerRpc);
        runtime.replaceFunction(0x0010ff08u, sdkService<ps2_stubs::sceSifInitIopHeap>);
        runtime.replaceFunction(0x0010ff90u, sdkService<ps2_stubs::sceSifAllocIopHeap>);
        runtime.replaceFunction(0x001105e8u, sdkService<ps2_stubs::sceSifLoadFileReset>);
        runtime.replaceFunction(0x00110c30u, loadModule);
        runtime.replaceFunction(0x001111b8u, sdkService<ps2_stubs::sceSifResetIop>);
        runtime.replaceFunction(0x001112f8u, sdkService<ps2_stubs::sceSifIsAliveIop>);
        runtime.replaceFunction(0x00111320u, sdkService<ps2_stubs::sceSifSyncIop>);
        runtime.replaceFunction(0x00111358u, sdkService<ps2_stubs::sceSifRebootIop>);
        // RPC SCMD 0x22 is the disc mode selector in libcdvd.
        runtime.replaceFunction(0x00114b60u, sdkService<ps2_stubs::sceCdMmode>);
        // SID 0x8000059a and its packet layout match libcdvd's sceCdDiskReady.
        runtime.replaceFunction(0x00114968u, sdkService<ps2_stubs::sceCdDiskReady>);
        // SCMD 3, with a four-byte response, is sceCdGetDiskType.
        runtime.replaceFunction(0x00115148u, sdkService<ps2_stubs::sceCdGetDiskType>);
        runtime.replaceFunction(0x00113ec8u, layerSearchFile);
#define BL3_SDK(Address, Name) runtime.replaceFunction(Address, sdkService<ps2_stubs::Name>);
#include "reviewed_sdk_bindings.inc"
#undef BL3_SDK
        runtime.replaceFunction(0x00113930u, setDiscCallback);
        runtime.replaceFunction(0x00114c28u, readDisc);
        runtime.replaceFunction(0x00140060u, traceCallbackList);
        runtime.replaceFunction(0x001400d0u, traceCallbackInit);
        }
        // loadELF configures host/cd roots and resets mcRoot; restore the launcher contract afterwards.
        paths = PS2Runtime::getIoPaths();
        paths.cdImage = disc;
        paths.mcRoot = executable.parent_path() / "saves";
        PS2Runtime::setIoPaths(paths);
        auto diagnosticInput = startDiagnosticInput();
        runtime.run();
        shutdownOriginalSpu2();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error de ejecución: " << error.what() << '\n';
        return 1;
    }
}
