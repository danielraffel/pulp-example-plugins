#pragma once

#include <atomic>
#include <cstdint>

namespace librarian {

class CaptureGate {
  public:
    enum class Status { kWaiting, kCopying, kLost, kReady, kOverflow, kFileLimit, kMalformed, kClosed };
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

    bool begin() {
        if (value_.load(std::memory_order_relaxed) > 1)
            return false;
        // A single operation claims the copy or records overlap. A producer
        // can only publish from 1, so a collision cannot revert to waiting.
        return value_.fetch_add(1, std::memory_order_acquire) == 0;
    }

    void finish(Status result) {
        std::uint64_t copying = 1;
        value_.compare_exchange_strong(copying, encode(result), std::memory_order_release,
                                       std::memory_order_relaxed);
    }

    Status status() const { return decode(value_.load(std::memory_order_relaxed)); }

    Status seal() {
        return decode(value_.exchange(encode(Status::kClosed), std::memory_order_acquire));
    }

  private:
    static constexpr std::uint64_t terminal = 1ull << 32;

    static std::uint64_t encode(Status state) {
        return state == Status::kWaiting ? 0 : terminal * static_cast<std::uint64_t>(state);
    }

    static Status decode(std::uint64_t value) {
        if (value >= terminal)
            return static_cast<Status>(value / terminal);
        if (value > 1)
            return Status::kLost;
        return value == 1 ? Status::kCopying : Status::kWaiting;
    }

    std::atomic<std::uint64_t> value_{0};
};

} // namespace librarian
