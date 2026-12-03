#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace focus {

// Something expensive that is created the first time it is needed and freed again after it has sat unused for a while (a language
// model: seconds to load, gigabytes to hold). Pure C++ and independent of any model, so the on-demand rule is tested without one.
//
//  * use() loads if needed, runs the callback with the resource, and restarts the idle clock.
//  * Only one use() runs at a time, and the resource is never freed while one is running (the idle watcher needs the same lock).
//  * idle <= 0 means "keep it": once loaded it stays until release() or destruction.
//  * loaded() is lock-free, so the UI thread can ask while a worker is in the middle of a long use().
template <typename T>
class LazyResource {
public:
    using Loader = std::function<std::unique_ptr<T>()>;  // returns nullptr when loading failed
    using Clock  = std::chrono::steady_clock;

    LazyResource(Loader loader, std::chrono::milliseconds idle) : loader_(std::move(loader)), idle_(idle) {
        if (idle_.count() > 0) watcher_ = std::thread([this] { watch(); });
    }
    LazyResource(const LazyResource&)            = delete;
    LazyResource& operator=(const LazyResource&) = delete;

    ~LazyResource() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (watcher_.joinable()) watcher_.join();
    }

    // false: the resource could not be loaded and the callback did not run. A callback that throws leaves the resource loaded
    // and the exception goes to the caller.
    template <typename F>
    bool use(F&& fn) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!value_) {
            value_ = loader_();
            if (!value_) return false;
            loaded_ = true;
        }
        // Declared after the lock, so it runs before the lock is released: the idle clock restarts when the callback ends (even by
        // an exception, and not counting the time spent loading), and the watcher is woken to work out when to free the resource.
        struct Touch {
            LazyResource& self;
            ~Touch() {
                self.lastUsed_ = Clock::now();
                self.wake_.notify_all();
            }
        } touch{*this};
        fn(*value_);
        return true;
    }

    bool loaded() const { return loaded_; }

    // Free it now (e.g. the user turned the model off). Waits for a use() in progress.
    void release() {
        std::lock_guard<std::mutex> lock(mutex_);
        value_.reset();
        loaded_ = false;
    }

private:
    void watch() {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!stop_) {
            if (!value_) {
                wake_.wait(lock, [this] { return stop_ || value_ != nullptr; });
                continue;
            }
            const auto due = lastUsed_ + idle_;
            if (Clock::now() >= due) {
                value_.reset();
                loaded_ = false;
                continue;
            }
            wake_.wait_until(lock, due);
        }
    }

    Loader loader_;
    std::chrono::milliseconds idle_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::unique_ptr<T> value_;
    Clock::time_point lastUsed_{};
    std::atomic<bool> loaded_{false};
    bool stop_ = false;
    std::thread watcher_;  // declared last: it starts only after everything above exists
};

}  // namespace focus
