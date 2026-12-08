#ifndef RADEN_UTIL_THREAD_POOL_H
#define RADEN_UTIL_THREAD_POOL_H

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#include "raden/util/exception.h"
#include "raden/util/thread_start.h"

namespace raden::util {

class ThreadPool {
   public:
    explicit ThreadPool(std::size_t num_threads) {
        if (num_threads == 0) {
            throw raden::util::Exception("num_threads == 0 は許可されません。");
        }
        workers_.reserve(num_threads);
        try {
            for (std::size_t i = 0; i < num_threads; ++i) {
                workers_.push_back(StartThread<std::thread>([this] { WorkerLoop(); }));
            }
        } catch (...) {
            StopAndJoin();
            throw;
        }
    }

    ~ThreadPool() { StopAndJoin(); }

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;

    template <typename Func>
    void ParallelFor(std::size_t count, Func&& func) {
        if (count == 0) return;
        if (busy_.exchange(true, std::memory_order_acquire)) {
            for (std::size_t i = 0; i < count; ++i) func(i);
            return;
        }
        auto call = [&func](std::size_t i) { func(i); };
        Job job(count, workers_.size() + 1, &RunChunk<decltype(call)>, &call);
        Run(job);
        busy_.store(false, std::memory_order_release);
        job.RethrowFirstError();
    }

   private:
    using ChunkFn = void (*)(void* func, std::size_t begin, std::size_t end);

    class Job {
       public:
        Job(std::size_t count, std::size_t max_chunks, ChunkFn run, void* func) noexcept
            : run_(run),
              func_(func),
              num_chunks_(std::min(count, max_chunks)),
              chunk_size_(count / num_chunks_),
              remainder_(count % num_chunks_),
              first_error_chunk_(num_chunks_) {}

        void Work() noexcept {
            for (std::size_t c = next_chunk_.fetch_add(1, std::memory_order_relaxed); c < num_chunks_;
                 c = next_chunk_.fetch_add(1, std::memory_order_relaxed)) {
                try {
                    run_(func_, ChunkBegin(c), ChunkBegin(c + 1));
                } catch (...) {
                    const std::lock_guard<std::mutex> lk(error_mutex_);
                    if (c < first_error_chunk_) {
                        first_error_chunk_ = c;
                        first_error_ = std::current_exception();
                    }
                }
            }
        }

        void RethrowFirstError() const {
            if (first_error_) std::rethrow_exception(first_error_);
        }

       private:
        std::size_t ChunkBegin(std::size_t c) const noexcept { return c * chunk_size_ + std::min(c, remainder_); }

        ChunkFn run_;
        void* func_;
        std::size_t num_chunks_;
        std::size_t chunk_size_;
        std::size_t remainder_;
        std::atomic<std::size_t> next_chunk_{0};
        std::mutex error_mutex_;
        std::size_t first_error_chunk_;
        std::exception_ptr first_error_;
    };

    template <typename F>
    static void RunChunk(void* func, std::size_t begin, std::size_t end) {
        F& f = *static_cast<F*>(func);
        for (std::size_t i = begin; i < end; ++i) f(i);
    }

    void Run(Job& job) noexcept {
        {
            const std::lock_guard<std::mutex> lk(mutex_);
            job_ = &job;
            ++generation_;
        }
        cv_.notify_all();
        job.Work();
        std::unique_lock<std::mutex> lk(mutex_);
        job_ = nullptr;
        idle_cv_.wait(lk, [this] { return active_ == 0; });
    }

    void StopAndJoin() {
        {
            const std::lock_guard<std::mutex> lk(mutex_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& w : workers_) {
            w.join();
        }
    }

    void WorkerLoop() {
        std::size_t seen = 0;
        while (true) {
            Job* job = nullptr;
            {
                std::unique_lock<std::mutex> lk(mutex_);
                cv_.wait(lk, [&] { return stop_ || generation_ != seen; });
                if (stop_) return;
                seen = generation_;
                if (job_ == nullptr) continue;
                job = job_;
                ++active_;
            }
            job->Work();
            bool last = false;
            {
                const std::lock_guard<std::mutex> lk(mutex_);
                last = --active_ == 0;
            }
            if (last) idle_cv_.notify_one();
        }
    }

    std::vector<std::thread> workers_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::condition_variable idle_cv_;
    Job* job_ = nullptr;
    std::size_t generation_ = 0;
    std::size_t active_ = 0;
    bool stop_ = false;
    std::atomic<bool> busy_{false};
};

}  // namespace raden::util

#endif  // RADEN_UTIL_THREAD_POOL_H
