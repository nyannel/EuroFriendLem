// Minimal compatibility shim for VSTGUI's Win32 task executor on MinGW.
// The original file uses the MSVC Concurrency Runtime (ppltasks.h) only as a
// serial task queue; executing the tasks in order on the calling thread is
// sufficient for the plug-in UI (which has no heavy background work here).
#pragma once
#include <functional>
#include <utility>

namespace concurrency {
template <typename T>
class task;

template <>
class task<void> {
public:
    task() = default;
    template <typename F>
    explicit task(F&& f) : fn_(std::forward<F>(f)) { run(); }

    template <typename F>
    task<void> then(F&& f) {
        run();
        return task<void>(std::forward<F>(f));
    }

    void run() {
        if (fn_) {
            auto f = std::move(fn_);
            fn_ = nullptr;
            f();
        }
    }

private:
    std::function<void()> fn_;
};
}  // namespace concurrency
