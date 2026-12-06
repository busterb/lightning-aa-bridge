#pragma once
// A single worker thread that runs queued jobs in order. The 1 Hz tick posts file writes here so a slow SD card (an fsync can take 100 ms or more) never stalls
// the main loop. The destructor finishes the queue before it returns, so a clean shutdown does not lose a record.
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace trip {
class AsyncWriter {
public:
    AsyncWriter() : th_([this] { run(); }) {}
    ~AsyncWriter() { { std::lock_guard<std::mutex> l(m_); stop_ = true; } cv_.notify_all(); if (th_.joinable()) th_.join(); }
    AsyncWriter(const AsyncWriter&) = delete; AsyncWriter& operator=(const AsyncWriter&) = delete;
    void post(std::function<void()> f) { { std::lock_guard<std::mutex> l(m_); q_.push_back(std::move(f)); } cv_.notify_one(); }
    size_t pending() const { std::lock_guard<std::mutex> l(m_); return q_.size(); }
private:
    void run() {
        for (;;) {
            std::function<void()> f;
            { std::unique_lock<std::mutex> l(m_); cv_.wait(l, [this] { return stop_ || !q_.empty(); }); if (q_.empty()) return; f = std::move(q_.front()); q_.pop_front(); }
            f();
        }
    }
    mutable std::mutex m_; std::condition_variable cv_; std::deque<std::function<void()>> q_; bool stop_ = false; std::thread th_;
};
}  // namespace trip
