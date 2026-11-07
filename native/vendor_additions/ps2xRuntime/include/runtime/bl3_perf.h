#pragma once

// Low-overhead aggregate timing used to locate runtime stalls in the
// Bomberman Land 3 port. Enabled only when BL3_PERF is set.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace bl3perf
{
    inline bool enabled()
    {
        static const bool value = std::getenv("BL3_PERF") != nullptr;
        return value;
    }

    inline uint64_t nowNs()
    {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    }

    struct Counters
    {
        std::atomic<uint64_t> presented{0};
        std::atomic<uint64_t> uploadCalls{0};
        std::atomic<uint64_t> uploadNs{0};
        std::atomic<uint64_t> latchNs{0};
        std::atomic<uint64_t> copyNs{0};
        std::atomic<uint64_t> texUpdateNs{0};
        std::atomic<uint64_t> presentSkipped{0};
        std::atomic<uint64_t> gsSubmitNs{0};
        std::atomic<uint64_t> gsBatches{0};
        std::atomic<uint64_t> gsPrimitives{0};
        std::atomic<uint64_t> gsUploadNs{0};
        std::atomic<uint64_t> gsUploadBytes{0};
        std::atomic<uint64_t> gsTriangleNs{0};
        std::atomic<uint64_t> gsSpriteNs{0};
        std::atomic<uint64_t> gsTriBatches{0};
        std::atomic<uint64_t> gsSpriteBatches{0};
        std::atomic<uint64_t> gsTexBatches{0};
        std::atomic<uint64_t> gsAbeBatches{0};
        std::atomic<uint64_t> gsFstBatches{0};
        std::atomic<uint64_t> gsZtestBatches{0};
        std::atomic<uint64_t> gsPixels{0};
        std::atomic<uint64_t> gsSampleCalls{0};
        std::atomic<uint64_t> gsSampleLinearCalls{0};
        std::atomic<uint64_t> gsSampleClutCalls{0};
        std::atomic<uint64_t> gsTexCT32Batches{0};
        std::atomic<uint64_t> gsTexCT16Batches{0};
        std::atomic<uint64_t> gsTexP8Batches{0};
        std::atomic<uint64_t> gsTexP4Batches{0};
        std::atomic<uint64_t> gsFbCT32Batches{0};
        std::atomic<uint64_t> gsFbCT16Batches{0};
        std::atomic<uint64_t> gsFbCT24Batches{0};
        std::atomic<uint64_t> mpegFeedNs{0};
        std::atomic<uint64_t> mpegFeeds{0};
        std::atomic<uint64_t> schedWaitNs{0};
        std::atomic<uint64_t> vblankTicks{0};
    };

    inline Counters &counters()
    {
        static Counters value;
        return value;
    }

    class ScopedTimer
    {
    public:
        explicit ScopedTimer(std::atomic<uint64_t> &target)
            : m_target(target), m_start(enabled() ? nowNs() : 0u) {}

        ~ScopedTimer()
        {
            if (m_start != 0u)
            {
                m_target.fetch_add(nowNs() - m_start, std::memory_order_relaxed);
            }
        }

        ScopedTimer(const ScopedTimer &) = delete;
        ScopedTimer &operator=(const ScopedTimer &) = delete;

    private:
        std::atomic<uint64_t> &m_target;
        uint64_t m_start;
    };
}
