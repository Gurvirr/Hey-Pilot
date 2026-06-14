#pragma once

#include <array>
#include <atomic>
#include <cstddef>

namespace pilot::core {

// Lock-free, wait-free single-producer / single-consumer bounded ring buffer.
//
// One thread may call try_push(); a different single thread may call try_pop().
// No mutexes, no allocation after construction. T is stored by value, so it
// should be trivially copyable (e.g. a POD audio frame).
//
// Capacity must be a power of two. One slot is reserved to distinguish the
// full and empty states, so the usable capacity is (Capacity - 1).
template <typename T, std::size_t Capacity>
class SpscRing {
    static_assert(Capacity >= 2, "Capacity must be at least 2");
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");

public:
    SpscRing() = default;
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;

    // Producer side. Copies item into the ring. Returns false if full
    // (the caller decides whether to drop or retry).
    bool try_push(const T& item) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & kMask;
        if (next == tail_.load(std::memory_order_acquire)) {
            return false;  // full
        }
        buffer_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    // Consumer side. Moves the oldest item into out. Returns false if empty.
    bool try_pop(T& out) {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) {
            return false;  // empty
        }
        out = buffer_[tail];
        tail_.store((tail + 1) & kMask, std::memory_order_release);
        return true;
    }

    bool empty() const {
        return head_.load(std::memory_order_acquire) ==
               tail_.load(std::memory_order_acquire);
    }

    static constexpr std::size_t capacity() { return Capacity - 1; }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    static constexpr std::size_t kCacheLine = 64;

    // Pad head and tail onto separate cache lines to avoid false sharing
    // between the producer and consumer threads. The alignment-induced padding
    // is intentional (that is the whole point), so silence MSVC's C4324.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
    alignas(kCacheLine) std::atomic<std::size_t> head_{0};
    alignas(kCacheLine) std::atomic<std::size_t> tail_{0};
    alignas(kCacheLine) std::array<T, Capacity> buffer_{};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
};

}  // namespace pilot::core
