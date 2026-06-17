#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>

namespace nm {
template <class T, std::size_t Capacity>
class SPSCRingBuffer {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<T>,
                  "SPSC ring buffer elements must be trivially copyable");

public:
    bool try_push(const T& x) noexcept {
        // Only the producer writes head_, so its own cursor needs no ordering.
        const std::size_t h = head_.load(std::memory_order_relaxed);
        const std::size_t nxt= (h + 1) & kMask;
        // Acquire the consumer's release before reusing a freed slot.
        if (nxt == tail_.load(std::memory_order_acquire)) {
            return false;
        }

        buf_[h] = x;
        // Publish the slot only after writing it.
        head_.store(nxt, std::memory_order_release);
        return true;
    }

    bool try_pop(T& x) noexcept {
        // Only the consumer writes tail_, so its own cursor needs no ordering.
        const std::size_t t = tail_.load(std::memory_order_relaxed);
        // Acquire the producer's release before reading a published slot.
        if (t == head_.load(std::memory_order_acquire)) {
            return false;
        }

        x = buf_[t];
        // Release the slot only after copying it out.
        tail_.store((t + 1) & kMask, std::memory_order_release);
        return true;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    alignas(64) std::atomic<std::size_t> head_{0};
    alignas(64) std::atomic<std::size_t> tail_{0};
    std::array<T, Capacity> buf_{};
};
}  // namespace nm
