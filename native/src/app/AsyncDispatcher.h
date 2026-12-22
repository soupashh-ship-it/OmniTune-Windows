#pragma once
// Owned bounded worker pool + UI-thread completion queue woken by a single parameterless WM_APP message.
// Guarantees:
//  - Worker exceptions are caught and logged (never std::terminate()).
//  - UI completions are owned via std::function (smart pointers), never raw leaked LPARAM pointers.
//  - shutdown() flips shuttingDown, discards pending tasks & UI completions cleanly, and joins all workers.

#include "core/Log.h"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ot::app {

class AsyncDispatcher {
public:
    explicit AsyncDispatcher(UINT wakeMessage,
                             std::size_t maxWorkers = 8,
                             std::size_t maxQueuedTasks = 512)
        : wakeMessage_(wakeMessage),
          maxWorkers_(maxWorkers > 0 ? maxWorkers : 1),
          maxQueuedTasks_(maxQueuedTasks > 0 ? maxQueuedTasks : 1) {}

    ~AsyncDispatcher() { shutdown(); }

    AsyncDispatcher(const AsyncDispatcher&) = delete;
    AsyncDispatcher& operator=(const AsyncDispatcher&) = delete;

    void setWindow(HWND hwnd) noexcept {
        hwnd_.store(hwnd, std::memory_order_release);
    }

    HWND window() const noexcept {
        return hwnd_.load(std::memory_order_acquire);
    }

    bool isShuttingDown() const noexcept {
        return shuttingDown_.load(std::memory_order_acquire);
    }

    // Dispatches a background job to the bounded lazy worker pool.
    // Returns false if shutting down or if the pending queue is full.
    bool dispatch(std::function<void()> task) {
        if (!task || isShuttingDown()) return false;
        {
            std::lock_guard<std::mutex> lock(workMu_);
            if (shuttingDown_.load(std::memory_order_relaxed)) return false;
            if (tasks_.size() >= maxQueuedTasks_) {
                ot::core::Log::warn("AsyncDispatcher", "Task queue full; dropping background task");
                return false;
            }
            tasks_.push_back(std::move(task));
            if (idleWorkers_ == 0 && workers_.size() < maxWorkers_) {
                try {
                    workers_.emplace_back([this] { workerLoop(); });
                } catch (const std::exception& ex) {
                    ot::core::Log::warn("AsyncDispatcher", std::string("Worker spawn failed: ") + ex.what());
                    if (workers_.empty()) {
                        tasks_.pop_back();
                        return false;
                    }
                } catch (...) {
                    ot::core::Log::warn("AsyncDispatcher", "Worker spawn failed");
                    if (workers_.empty()) {
                        tasks_.pop_back();
                        return false;
                    }
                }
            }
        }
        workCv_.notify_one();
        return true;
    }

    // Queues a callback to run on the UI thread via the single parameterless wake message.
    // Returns false if shutting down or the window handle is invalid.
    bool postUi(std::function<void()> fn) {
        if (!fn || isShuttingDown()) return false;
        HWND hwnd = hwnd_.load(std::memory_order_acquire);
        if (!hwnd || !::IsWindow(hwnd)) return false;
        {
            std::lock_guard<std::mutex> lock(uiMu_);
            if (shuttingDown_.load(std::memory_order_relaxed)) return false;
            uiQueue_.push_back(std::move(fn));
        }
        bool expected = false;
        if (wakePending_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            hwnd = hwnd_.load(std::memory_order_acquire);
            if (!hwnd || !::IsWindow(hwnd) || !::PostMessageW(hwnd, wakeMessage_, 0, 0)) {
                wakePending_.store(false, std::memory_order_release);
            }
        }
        return true;
    }

    // Delivers a typed completion payload to an existing WM_APP message handler on the UI thread.
    // Ownership stays inside std::shared_ptr<std::unique_ptr<T>> until the UI thread synchronously
    // dispatches it, so shutdown/closed-window drops never leak.
    template <typename T>
    bool postCompletion(UINT message, std::unique_ptr<T> payload, WPARAM wparam = 0) {
        if (!payload || isShuttingDown()) return false;
        auto holder = std::make_shared<std::unique_ptr<T>>(std::move(payload));
        return postUi([this, message, wparam, holder = std::move(holder)]() mutable {
            HWND hwnd = hwnd_.load(std::memory_order_acquire);
            if (isShuttingDown() || !hwnd || !::IsWindow(hwnd) || !*holder) return;
            T* raw = holder->release();
            ::SendMessageW(hwnd, message, wparam, reinterpret_cast<LPARAM>(raw));
        });
    }

    // Delivers a parameterless or scalar WM_APP message on the UI thread via the wake queue.
    bool postMessage(UINT message, WPARAM wparam = 0, LPARAM lparam = 0) {
        if (isShuttingDown()) return false;
        return postUi([this, message, wparam, lparam]() {
            HWND hwnd = hwnd_.load(std::memory_order_acquire);
            if (isShuttingDown() || !hwnd || !::IsWindow(hwnd)) return;
            ::SendMessageW(hwnd, message, wparam, lparam);
        });
    }

    // Must be called only from the UI thread when wakeMessage_ arrives.
    void drainUi() {
        wakePending_.store(false, std::memory_order_release);
        std::vector<std::function<void()>> batch;
        {
            std::lock_guard<std::mutex> lock(uiMu_);
            if (shuttingDown_.load(std::memory_order_relaxed) || uiQueue_.empty()) return;
            batch.swap(uiQueue_);
        }
        for (auto& fn : batch) {
            if (isShuttingDown()) return;
            try {
                if (fn) fn();
            } catch (const std::exception& ex) {
                ot::core::Log::warn("AsyncDispatcher", std::string("UI completion exception: ") + ex.what());
            } catch (...) {
                ot::core::Log::warn("AsyncDispatcher", "UI completion unknown exception");
            }
        }
    }

    // Stops accepting new work, discards queued tasks and pending UI completions, and joins all workers.
    void shutdown() {
        shuttingDown_.store(true, std::memory_order_release);
        std::vector<std::thread> toJoin;
        {
            std::lock_guard<std::mutex> lock(workMu_);
            tasks_.clear();
            toJoin.swap(workers_);
        }
        workCv_.notify_all();
        const auto selfId = std::this_thread::get_id();
        for (auto& t : toJoin) {
            if (!t.joinable()) continue;
            if (t.get_id() == selfId) {
                t.detach();
            } else {
                t.join();
            }
        }
        std::vector<std::function<void()>> discard;
        {
            std::lock_guard<std::mutex> lock(uiMu_);
            discard.swap(uiQueue_);
        }
        discard.clear();
    }

private:
    void workerLoop() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(workMu_);
                ++idleWorkers_;
                workCv_.wait(lock, [this] {
                    return shuttingDown_.load(std::memory_order_acquire) || !tasks_.empty();
                });
                --idleWorkers_;
                if (shuttingDown_.load(std::memory_order_acquire) && tasks_.empty()) return;
                if (tasks_.empty()) continue;
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            if (shuttingDown_.load(std::memory_order_acquire)) continue;
            try {
                task();
            } catch (const std::exception& ex) {
                ot::core::Log::warn("AsyncDispatcher", std::string("Worker exception: ") + ex.what());
            } catch (...) {
                ot::core::Log::warn("AsyncDispatcher", "Worker unknown exception");
            }
        }
    }

    UINT wakeMessage_ = 0;
    std::size_t maxWorkers_ = 8;
    std::size_t maxQueuedTasks_ = 512;
    std::atomic<HWND> hwnd_{nullptr};
    std::atomic<bool> shuttingDown_{false};

    std::mutex workMu_;
    std::condition_variable workCv_;
    std::deque<std::function<void()>> tasks_;
    std::vector<std::thread> workers_;
    std::size_t idleWorkers_ = 0;

    std::mutex uiMu_;
    std::vector<std::function<void()>> uiQueue_;
    std::atomic<bool> wakePending_{false};
};

} // namespace ot::app
