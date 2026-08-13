#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
#define CHUNK_HAS_CPU_WORKERS 0
#else
#define CHUNK_HAS_CPU_WORKERS 1
#endif

class WorkerPool {
public:
    explicit WorkerPool(unsigned extra = 0) {
#if CHUNK_HAS_CPU_WORKERS
        unsigned n = std::max(1u, std::thread::hardware_concurrency());
        if (extra > 0) n = extra;
        // Leave one core for the render/submit thread.
        n = std::max(1u, n > 1 ? n - 1 : 1);
        workers_.reserve(n);
        for (unsigned i = 0; i < n; ++i) {
            workers_.emplace_back([this] { loop(); });
        }
#else
        (void)extra;
#endif
    }

    ~WorkerPool() {
#if CHUNK_HAS_CPU_WORKERS
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) t.join();
        }
#endif
    }

    unsigned thread_count() const {
#if CHUNK_HAS_CPU_WORKERS
        return static_cast<unsigned>(workers_.size());
#else
        return 1;
#endif
    }

    void enqueue(std::function<void()> job) {
#if CHUNK_HAS_CPU_WORKERS
        {
            std::lock_guard<std::mutex> lock(mutex_);
            jobs_.push(std::move(job));
        }
        cv_.notify_one();
#else
        job();
#endif
    }

    template <typename Fn>
    void parallel_for(uint32_t begin, uint32_t end, Fn fn) {
        if (begin >= end) return;
#if !CHUNK_HAS_CPU_WORKERS
        for (uint32_t i = begin; i < end; ++i) fn(i);
        return;
#else
        const unsigned threads = std::max(1u, thread_count());
        const uint32_t count = end - begin;
        const uint32_t chunk = std::max(1u, (count + threads - 1) / threads);
        std::atomic<unsigned> remaining{0};
        std::mutex done_mutex;
        std::condition_variable done_cv;

        for (unsigned t = 0; t < threads; ++t) {
            uint32_t a = begin + t * chunk;
            if (a >= end) break;
            uint32_t b = std::min(end, a + chunk);
            remaining.fetch_add(1, std::memory_order_relaxed);
            enqueue([&, a, b] {
                for (uint32_t i = a; i < b; ++i) fn(i);
                if (remaining.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    std::lock_guard<std::mutex> lock(done_mutex);
                    done_cv.notify_one();
                }
            });
        }
        std::unique_lock<std::mutex> lock(done_mutex);
        done_cv.wait(lock, [&] { return remaining.load(std::memory_order_acquire) == 0; });
#endif
    }

    void wait_idle() {
#if CHUNK_HAS_CPU_WORKERS
        std::unique_lock<std::mutex> lock(mutex_);
        idle_cv_.wait(lock, [&] { return jobs_.empty() && active_ == 0; });
#endif
    }

private:
#if CHUNK_HAS_CPU_WORKERS
    void loop() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] { return stop_ || !jobs_.empty(); });
                if (stop_ && jobs_.empty()) return;
                job = std::move(jobs_.front());
                jobs_.pop();
                ++active_;
            }
            job();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                --active_;
                if (jobs_.empty() && active_ == 0) idle_cv_.notify_all();
            }
        }
    }

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> jobs_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    bool stop_ = false;
    unsigned active_ = 0;
#endif
};
