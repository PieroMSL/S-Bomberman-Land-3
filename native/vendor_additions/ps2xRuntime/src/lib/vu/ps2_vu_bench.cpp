// VU1 benchmark: record a run of VU worker jobs in the game and replay it in isolation (diagnostic only).
//
// BL3_VU_REC=<file>            record, once BL3_VU_REC_DELAY seconds (default 200) have passed since the first
//                              worker job, the next BL3_VU_REC_JOBS jobs (default 60) and the state they start from.
// BL3_VU_BENCH=<file>          at the first worker job, replay the recording BL3_VU_BENCH_ITERS times (default 8)
//                              from the recorded state, hash every GIF packet (PATH1/2/3) instead of drawing it,
//                              print the time of each pass and the output hash, then end the process.
//                              tools/build_pgo.ps1 uses it as the VU1 training run of the PGO build.
//
// Between VU programs the interpreter keeps only its architectural state (execute() resets the scheduler), so the
// recorded state is VU1State, VU1 code/data memory and the VIF1 registers. The output hash covers every GIF packet,
// the final VU1 state and VU1 data memory: two builds that replay the same recording must print the same hash.

#include "runtime/ps2_memory.h"
#include "runtime/ps2_vu1.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace
{
    constexpr uint32_t kMagic = 0x42555631u; // "1VUB"

    struct Recording
    {
        std::vector<uint8_t> code, data;
        VIFRegisters vif1{};
        bool path3Masked = false;
        uint32_t pendingQwc = 0u;
        bool pendingHl = false;
        VU1State state{};
        struct Job
        {
            std::vector<std::vector<uint8_t>> gif, vif1;
        };
        std::vector<Job> jobs;
    };

    void put(FILE *f, const void *p, size_t n) { std::fwrite(p, 1, n, f); }
    bool get(FILE *f, void *p, size_t n) { return std::fread(p, 1, n, f) == n; }

    void putPackets(FILE *f, const std::vector<std::vector<uint8_t>> &packets)
    {
        const uint32_t count = static_cast<uint32_t>(packets.size());
        put(f, &count, 4);
        for (const auto &packet : packets)
        {
            const uint32_t size = static_cast<uint32_t>(packet.size());
            put(f, &size, 4);
            put(f, packet.data(), size);
        }
    }

    bool getPackets(FILE *f, std::vector<std::vector<uint8_t>> &packets)
    {
        uint32_t count = 0;
        if (!get(f, &count, 4))
            return false;
        packets.resize(count);
        for (auto &packet : packets)
        {
            uint32_t size = 0;
            if (!get(f, &size, 4))
                return false;
            packet.resize(size);
            if (size && !get(f, packet.data(), size))
                return false;
        }
        return true;
    }

    uint64_t fnv(uint64_t h, const void *p, size_t n)
    {
        const auto *b = static_cast<const uint8_t *>(p);
        for (size_t k = 0; k < n; ++k)
            h = (h ^ b[k]) * 0x100000001b3ull;
        return h;
    }

    double envNumber(const char *name, double fallback)
    {
        const char *value = std::getenv(name);
        return value && *value ? std::atof(value) : fallback;
    }

    [[noreturn]] void endProcess(int code)
    {
        std::fflush(stdout);
        std::fflush(stderr);
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
#endif
        std::_Exit(code);
    }
}

bool PS2Memory::vuBenchJob(const std::vector<std::vector<uint8_t>> &gif, const std::vector<std::vector<uint8_t>> &vif1)
{
    static const char *recordPath = std::getenv("BL3_VU_REC");
    static const char *benchPath = std::getenv("BL3_VU_BENCH");
    if ((!recordPath && !benchPath) || !m_benchVu1)
        return false;

    if (benchPath)
    {
        Recording rec;
        FILE *f = std::fopen(benchPath, "rb");
        uint32_t magic = 0, stateSize = 0, jobCount = 0;
        bool ok = f && get(f, &magic, 4) && magic == kMagic && get(f, &stateSize, 4) && stateSize == sizeof(VU1State);
        if (ok)
        {
            rec.code.resize(PS2_VU1_CODE_SIZE);
            rec.data.resize(PS2_VU1_DATA_SIZE);
            ok = get(f, rec.code.data(), rec.code.size()) && get(f, rec.data.data(), rec.data.size()) &&
                 get(f, &rec.vif1, sizeof(rec.vif1)) && get(f, &rec.path3Masked, 1) && get(f, &rec.pendingQwc, 4) &&
                 get(f, &rec.pendingHl, 1) && get(f, &rec.state, sizeof(rec.state)) && get(f, &jobCount, 4);
        }
        if (ok)
        {
            rec.jobs.resize(jobCount);
            for (auto &job : rec.jobs)
                ok = ok && getPackets(f, job.gif) && getPackets(f, job.vif1);
        }
        if (f)
            std::fclose(f);
        if (!ok)
        {
            std::fprintf(stderr, "[vu-bench] cannot read %s\n", benchPath);
            endProcess(2);
        }

        const int iterations = static_cast<int>(envNumber("BL3_VU_BENCH_ITERS", 8));
        uint64_t hash = 0;
        m_benchGifHash = &hash;
        double best = 1e30, total = 0.0;
        uint64_t firstHash = 0;
        bool stable = true;
        for (int it = 0; it < iterations; ++it)
        {
            if (std::memcmp(m_vu1Code, rec.code.data(), rec.code.size()) != 0)
            {
                std::memcpy(m_vu1Code, rec.code.data(), rec.code.size());
                markVU1CodeModified();
            }
            std::memcpy(m_vu1Data, rec.data.data(), rec.data.size());
            vif1_regs = rec.vif1;
            m_path3Masked = rec.path3Masked;
            m_vif1PendingPath2ImageQwc = rec.pendingQwc;
            m_vif1PendingPath2DirectHl = rec.pendingHl;
            m_benchVu1->benchRestore(rec.state);
            hash = 0xcbf29ce484222325ull;

            const auto start = std::chrono::steady_clock::now();
            for (const auto &job : rec.jobs)
            {
                // BL3_VU_BENCH_TRACE=<file>: hash of every job on its own, to find the first one where two engines differ.
                static FILE *const trace = std::getenv("BL3_VU_BENCH_TRACE") ? std::fopen(std::getenv("BL3_VU_BENCH_TRACE"), "w") : nullptr;
                const uint64_t before = hash;
                if (trace)
                    hash = 0xcbf29ce484222325ull;
                for (const auto &packet : job.gif)
                    submitGifPacket(GifPathId::Path3, packet.data(), static_cast<uint32_t>(packet.size()), false);
                for (const auto &data : job.vif1)
                    processVIF1Data(data.data(), static_cast<uint32_t>(data.size()));
                if (trace)
                {
                    std::fprintf(trace, "%d %zu %016llx %016llx\n", it, static_cast<size_t>(&job - rec.jobs.data()),
                                 static_cast<unsigned long long>(hash),
                                 static_cast<unsigned long long>(fnv(0xcbf29ce484222325ull, m_vu1Data, PS2_VU1_DATA_SIZE)));
                    std::fflush(trace);
                    hash = before * 31u + hash;
                }
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

            // Part hashes, to compare two VU1 engines whose bookkeeping (cycle counter, unused flags) differs.
            const VU1State &st = m_benchVu1->state();
            const uint64_t empty = 0xcbf29ce484222325ull;
            std::fprintf(stderr, "[vu-bench] packets=%016llx data=%016llx vf=%016llx vi=%016llx\n",
                         static_cast<unsigned long long>(hash),
                         static_cast<unsigned long long>(fnv(empty, m_vu1Data, PS2_VU1_DATA_SIZE)),
                         static_cast<unsigned long long>(fnv(empty, st.vf, sizeof(st.vf))),
                         static_cast<unsigned long long>(fnv(empty, st.vi, sizeof(st.vi))));
            hash = fnv(hash, &m_benchVu1->state(), sizeof(VU1State));
            hash = fnv(hash, m_vu1Data, PS2_VU1_DATA_SIZE);
            if (it == 0)
                firstHash = hash;
            else if (hash != firstHash)
                stable = false;
            best = ms < best ? ms : best;
            total += ms;
            std::fprintf(stderr, "[vu-bench] iter=%d ms=%.3f hash=%016llx\n", it, ms, static_cast<unsigned long long>(hash));
        }
        m_benchGifHash = nullptr;
        std::fprintf(stderr, "[vu-bench] jobs=%zu best_ms=%.3f mean_ms=%.3f hash=%016llx stable=%d\n", rec.jobs.size(),
                     best, total / iterations, static_cast<unsigned long long>(firstHash), stable ? 1 : 0);
        endProcess(stable ? 0 : 3);
    }

    // Recording: observe only, the job then runs as usual.
    static const auto firstJob = std::chrono::steady_clock::now();
    static const double delay = envNumber("BL3_VU_REC_DELAY", 200);
    static const uint32_t wanted = static_cast<uint32_t>(envNumber("BL3_VU_REC_JOBS", 60));
    static FILE *out = nullptr;
    static uint32_t written = 0;
    static bool finished = false;
    if (finished)
        return false;
    if (!out)
    {
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - firstJob).count() < delay)
            return false;
        out = std::fopen(recordPath, "wb");
        if (!out)
        {
            finished = true;
            return false;
        }
        const uint32_t stateSize = sizeof(VU1State);
        put(out, &kMagic, 4);
        put(out, &stateSize, 4);
        put(out, m_vu1Code, PS2_VU1_CODE_SIZE);
        put(out, m_vu1Data, PS2_VU1_DATA_SIZE);
        put(out, &vif1_regs, sizeof(vif1_regs));
        put(out, &m_path3Masked, 1);
        put(out, &m_vif1PendingPath2ImageQwc, 4);
        put(out, &m_vif1PendingPath2DirectHl, 1);
        put(out, &m_benchVu1->state(), sizeof(VU1State));
        put(out, &wanted, 4);
    }
    putPackets(out, gif);
    putPackets(out, vif1);
    if (++written == wanted)
    {
        std::fclose(out);
        finished = true;
        std::fprintf(stderr, "[vu-rec] recorded %u jobs into %s\n", written, recordPath);
    }
    return false;
}
