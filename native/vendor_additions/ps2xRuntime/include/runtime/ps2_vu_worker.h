#ifndef PS2_VU_WORKER_H
#define PS2_VU_WORKER_H

#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>
#include <cstdio>

// BL3_VU_WORKER=1: VIF1 processing (MSCAL/MSCNT -> VU1 run to completion), PATH1 XGKICK, PATH2
// DIRECT and PATH3 GIF DMA submission, and the GS packet processing behind them all run on ONE
// worker thread, in the order the EE produced them. Everything that thread touches (vif1_regs,
// VU1 code/data, m_path3Masked + its FIFO, the GifArbiter queue, the GS frontend/backend) is owned
// by it while jobs are pending; an EE-side access to any of it must call drain() first.
//
// Jobs are coarse (one per DMA kick), so a mutex-protected deque is enough: producers are the
// guest-executing threads (serialized by the EE scheduler), the consumer is the worker.
class Ps2VuWorker
{
public:
    using Job = std::function<void()>;

    static bool enabledByEnv()
    {
        static const bool enabled = []
        {
            const char *value = std::getenv("BL3_VU_WORKER");
            return value != nullptr && value[0] == '1';
        }();
        return enabled;
    }

    Ps2VuWorker() = default;
    Ps2VuWorker(const Ps2VuWorker &) = delete;
    Ps2VuWorker &operator=(const Ps2VuWorker &) = delete;
    ~Ps2VuWorker() { stop(); }

    // True on the worker thread itself: worker-side code paths never drain (that would self-deadlock).
    static bool onWorkerThread() { return t_isWorker; }

    void enqueue(Job job)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_thread.joinable())
                m_thread = std::thread([this] { loop(); });
            m_jobs.push_back(std::move(job));
            ++m_submitted;
        }
        m_workCv.notify_one();
    }

    // Barrier: returns once every job enqueued before this call has finished. Safe from any
    // non-worker thread. With rethrow, a job that threw is rethrown here (first such drain after
    // the failure); the host presentation thread drains with rethrow=false.
    void drain(bool rethrow = true)
    {
        if (t_isWorker)
            return;
        std::exception_ptr failure;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_completed == m_submitted && (!rethrow || !m_failure))
                return;
            const uint64_t ticket = m_submitted;
            const auto waitStart = std::chrono::steady_clock::now();
            m_doneCv.wait(lock, [&] { return m_completed >= ticket; });
            s_drainWaitNs += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - waitStart).count();
            ++s_drainWaits;
            if (rethrow)
            {
                failure = std::move(m_failure);
                m_failure = nullptr;
            }
        }
        if (failure)
            std::rethrow_exception(failure);
    }

    void stop()
    {
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (!m_thread.joinable())
                return;
            m_doneCv.wait(lock, [&] { return m_completed == m_submitted; });
            m_stop = true;
        }
        m_workCv.notify_one();
        m_thread.join();
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = false;
        m_failure = nullptr;
    }

private:
    void loop()
    {
        t_isWorker = true;
        for (;;)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                m_workCv.wait(lock, [&] { return m_stop || !m_jobs.empty(); });
                if (m_jobs.empty())
                    return;
                job = std::move(m_jobs.front());
                m_jobs.pop_front();
            }
            std::exception_ptr failure;
            const auto jobStart = std::chrono::steady_clock::now();
            try
            {
                job();
            }
            catch (...)
            {
                failure = std::current_exception();
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (failure && !m_failure)
                    m_failure = failure;
                ++m_completed;
            }
            m_doneCv.notify_all();
            reportStats(jobStart);
        }
    }

    // BL3_PERF=1: once per second, worker busy time and EE time blocked in drain().
    void reportStats(std::chrono::steady_clock::time_point jobStart)
    {
        static const bool perf = [] { const char *v = std::getenv("BL3_PERF"); return v && v[0] == '1'; }();
        if (!perf)
            return;
        const auto now = std::chrono::steady_clock::now();
        m_busyNs += std::chrono::duration_cast<std::chrono::nanoseconds>(now - jobStart).count();
        ++m_jobsRun;
        if (m_statStart.time_since_epoch().count() == 0)
            m_statStart = now;
        const double elapsed = std::chrono::duration<double>(now - m_statStart).count();
        if (elapsed < 1.0)
            return;
        const uint64_t waitNs = s_drainWaitNs.exchange(0);
        const uint64_t waits = s_drainWaits.exchange(0);
        std::fprintf(stderr, "[vu-worker] elapsed=%.3f jobs=%llu busy=%.1f%% ee_drain_wait=%.1f%% drains=%llu\n", elapsed,
                     static_cast<unsigned long long>(m_jobsRun), 100.0 * m_busyNs / (elapsed * 1e9),
                     100.0 * waitNs / (elapsed * 1e9), static_cast<unsigned long long>(waits));
        m_busyNs = 0;
        m_jobsRun = 0;
        m_statStart = now;
    }

    static inline std::atomic<uint64_t> s_drainWaitNs{0};
    static inline std::atomic<uint64_t> s_drainWaits{0};
    uint64_t m_busyNs = 0;
    uint64_t m_jobsRun = 0;
    std::chrono::steady_clock::time_point m_statStart{};

    static inline thread_local bool t_isWorker = false;

    std::mutex m_mutex;
    std::condition_variable m_workCv;
    std::condition_variable m_doneCv;
    std::deque<Job> m_jobs;
    uint64_t m_submitted = 0;
    uint64_t m_completed = 0;
    bool m_stop = false;
    std::exception_ptr m_failure;
    std::thread m_thread;
};

#endif // PS2_VU_WORKER_H
