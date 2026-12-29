#pragma once

#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/spsc_queue.hpp"
#include "lob/thread_utils.hpp"
#include "lob/types.hpp"

namespace lob {

enum class EventType : std::uint8_t {
    Add      = 0,
    Cancel   = 1,
    Modify   = 2,
    Shutdown = 3
};

/**
 * Compact, trivially copyable message passed from the feed producer thread
 * to the matching engine consumer thread over the lock-free SPSC queue.
 */
struct OrderEvent {
    OrderRequest req{};
    EventType    type{EventType::Add};

    [[nodiscard]] static constexpr OrderEvent make_add(const OrderRequest& req) noexcept {
        return OrderEvent{.req = req, .type = EventType::Add};
    }

    [[nodiscard]] static constexpr OrderEvent make_cancel(OrderId id) noexcept {
        OrderRequest req{};
        req.id = id;
        return OrderEvent{.req = req, .type = EventType::Cancel};
    }

    [[nodiscard]] static constexpr OrderEvent make_modify(OrderId id, Price new_price,
                                                          Qty new_qty) noexcept {
        OrderRequest req{};
        req.id    = id;
        req.price = new_price;
        req.qty   = new_qty;
        return OrderEvent{.req = req, .type = EventType::Modify};
    }

    [[nodiscard]] static constexpr OrderEvent make_shutdown() noexcept {
        return OrderEvent{.req = {}, .type = EventType::Shutdown};
    }
};

struct EngineStats {
    std::size_t events_processed{0};
    std::size_t trades_executed{0};
};

/**
 * Decoupled Producer -> Lock-Free SPSC Queue -> Consumer Matching Engine pipeline.
 *
 * The consumer thread owns the hot matching loop over any IOrderBook implementation
 * and pre-reserves its trades buffer to avoid hot-path heap allocations.
 */
template <std::size_t QueueCapacity = 65536>
class MatchingEngine {
public:
    explicit MatchingEngine(IOrderBook& book,
                            int producer_core = -1,
                            int consumer_core = -1,
                            std::size_t trades_reserve = 256)
        : book_(book),
          producer_core_(producer_core),
          consumer_core_(consumer_core),
          trades_reserve_(trades_reserve) {}

    ~MatchingEngine() {
        stop();
    }

    MatchingEngine(const MatchingEngine&) = delete;
    MatchingEngine& operator=(const MatchingEngine&) = delete;

    /** Start the consumer matching thread. */
    void start() {
        if (running_) {
            return;
        }
        stats_ = EngineStats{};
        running_ = true;
        consumer_thread_ = std::thread([this]() { consume_loop(); });
    }

    /** Non-blocking submit from the single producer thread. */
    [[nodiscard]] bool try_submit(const OrderEvent& event) noexcept {
        return queue_.try_push(event);
    }

    /** Busy-wait submit from the single producer thread until enqueued. */
    void submit(const OrderEvent& event) noexcept {
        while (!queue_.try_push(event)) {
            std::this_thread::yield();
        }
    }

    /** Send Shutdown and join the consumer thread. Safe to call multiple times. */
    void stop() {
        if (!running_) {
            return;
        }
        submit(OrderEvent::make_shutdown());
        if (consumer_thread_.joinable()) {
            consumer_thread_.join();
        }
        running_ = false;
    }

    /**
     * Convenience helper: start consumer, run producer on a dedicated thread
     * streaming `events` with optional core pinning, wait for completion, and
     * return final stats.
     */
    EngineStats run_producer(const std::vector<OrderEvent>& events) {
        start();
        std::thread producer([this, &events]() {
            if (producer_core_ >= 0) {
                (void)pin_thread_to_core(producer_core_);
            }
            for (const auto& ev : events) {
                submit(ev);
            }
        });
        producer.join();
        stop();
        return stats_;
    }

    [[nodiscard]] const EngineStats& stats() const noexcept {
        return stats_;
    }

private:
    void consume_loop() {
        if (consumer_core_ >= 0) {
            (void)pin_thread_to_core(consumer_core_);
        }

        std::vector<Trade> trades;
        trades.reserve(trades_reserve_);

        OrderEvent event{};
        for (;;) {
            if (!queue_.try_pop(event)) {
                continue;
            }

            if (event.type == EventType::Shutdown) {
                break;
            }

            trades.clear();
            switch (event.type) {
                case EventType::Add:
                    book_.add_order(event.req, trades);
                    break;
                case EventType::Cancel:
                    (void)book_.cancel_order(event.req.id);
                    break;
                case EventType::Modify:
                    (void)book_.modify_order(event.req.id, event.req.price, event.req.qty, trades);
                    break;
                case EventType::Shutdown:
                    break;
            }

            ++stats_.events_processed;
            stats_.trades_executed += trades.size();
        }
    }

    IOrderBook&                             book_;
    int                                     producer_core_;
    int                                     consumer_core_;
    std::size_t                             trades_reserve_;
    SpscQueue<OrderEvent, QueueCapacity>    queue_{};
    std::thread                             consumer_thread_{};
    EngineStats                             stats_{};
    bool                                    running_{false};
};

}  // namespace lob
