// A minimal lazy generator on C++20 coroutines (like a Python generator):
// the body runs up to each co_yield when next() is called.
#pragma once

#include <coroutine>
#include <exception>
#include <optional>
#include <utility>

namespace ist {

template <class T>
class Generator {
public:
    struct promise_type {
        std::optional<T> value;
        std::exception_ptr error;

        Generator get_return_object() {
            return Generator(std::coroutine_handle<promise_type>::from_promise(*this));
        }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        std::suspend_always yield_value(T v) {
            value = std::move(v);
            return {};
        }
        void return_void() {}
        void unhandled_exception() { error = std::current_exception(); }
    };

    Generator() = default;
    explicit Generator(std::coroutine_handle<promise_type> h) : h_(h) {}
    Generator(Generator&& o) noexcept : h_(std::exchange(o.h_, {})) {}
    Generator& operator=(Generator&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = std::exchange(o.h_, {});
        }
        return *this;
    }
    Generator(const Generator&) = delete;
    Generator& operator=(const Generator&) = delete;
    ~Generator() { reset(); }

    // The next value, or nothing once the body has returned. An exception
    // thrown by the body is rethrown here.
    std::optional<T> next() {
        if (!h_ || h_.done()) return std::nullopt;
        h_.promise().value.reset();
        h_.resume();
        if (h_.promise().error) {
            auto e = std::exchange(h_.promise().error, nullptr);
            std::rethrow_exception(e);
        }
        if (h_.done()) return std::nullopt;
        return std::move(h_.promise().value);
    }

private:
    void reset() {
        if (h_) h_.destroy();
        h_ = {};
    }
    std::coroutine_handle<promise_type> h_{};
};

}  // namespace ist

// Python's `yield from gen` inside a Generator body.
#define IST_YIELD_FROM(gen_expr)                         \
    for (auto ist_yf_gen_ = (gen_expr);;) {              \
        auto ist_yf_val_ = ist_yf_gen_.next();           \
        if (!ist_yf_val_) break;                         \
        co_yield std::move(*ist_yf_val_);                \
    }
