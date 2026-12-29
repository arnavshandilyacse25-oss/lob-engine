#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace lob {

inline constexpr std::size_t kCacheLineSize = 64;

/**
 * Lock-free, bounded, Single-Producer Single-Consumer (SPSC) ring buffer.
 *
 * Design highlights:
 *  - Separate cache lines (alignas(64)) for producer index, consumer index, and buffer
 *    to eliminate false sharing across CPU cores.
 *  - Uses acquire/release ordering only (relaxed for the owning thread's index);
 *    no seq_cst barriers on the hot path.
 *  - Caches peer indices locally (cached_tail_ / cached_head_) to minimize cross-core
 *    cache-line bouncing.
 *  - Free-running monotonic indices allow using all `Capacity` slots without wasting one.
 */
template <typename T, std::size_t Capacity>
class SpscQueue {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "SpscQueue Capacity must be a power of 2 and >= 2");
    static_assert(std::is_trivially_copyable_v<T> || std::is_nothrow_move_assignable_v<T>,
                  "SpscQueue element type must be trivially copyable or nothrow move-assignable");

public:
    SpscQueue() = default;
    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;
    SpscQueue(SpscQueue&&) = delete;
    SpscQueue& operator=(SpscQueue&&) = delete;

    /**
     * Non-blocking push called exclusively by the producer thread.
     * Returns true if the item was enqueued, false if the queue is full.
     */
    [[nodiscard]] bool try_push(const T& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head - cached_tail_ == Capacity) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (head - cached_tail_ == Capacity) {
                return false;
            }
        }
        buffer_[head & kMask] = item;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    /**
     * Non-blocking pop called exclusively by the consumer thread.
     * Returns true if an item was dequeued into `item`, false if the queue is empty.
     */
    [[nodiscard]] bool try_pop(T& item) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (cached_head_ == tail) {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (cached_head_ == tail) {
                return false;
            }
        }
        if constexpr (std::is_trivially_copyable_v<T>) {
            item = buffer_[tail & kMask];
        } else {
            item = std::move(buffer_[tail & kMask]);
        }
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    /** Approximate number of elements currently in the queue. */
    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        return head - tail;
    }

    /** Returns true if the queue appears empty. */
    [[nodiscard]] bool empty() const noexcept {
        return size_approx() == 0;
    }

    [[nodiscard]] static constexpr std::size_t capacity() noexcept {
        return Capacity;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;

    // Producer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    // Consumer-owned cache line
    alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};

    // Ring storage aligned to its own cache line
    alignas(kCacheLineSize) std::array<T, Capacity> buffer_{};
};

}  // namespace lob
