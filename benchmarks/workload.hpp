#pragma once

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "lob/matching_engine.hpp"
#include "lob/types.hpp"

namespace lob::bench {

inline constexpr Price kBenchMinPrice = 9'000;
inline constexpr Price kBenchMaxPrice = 11'000;

/**
 * Generate a deterministic realistic order flow stream:
 *   ~45% limit adds, ~40% cancels, ~10% modifies, ~5% market orders.
 */
inline std::vector<OrderEvent> generate_workload(std::size_t num_ops,
                                                 std::uint64_t seed = 0xDEADBEEF12345678ULL) {
    std::vector<OrderEvent> events;
    events.reserve(num_ops);

    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<Price> price_dist(kBenchMinPrice, kBenchMaxPrice);
    std::uniform_int_distribution<Qty> qty_dist(1, 100);
    std::uniform_int_distribution<int> side_dist(0, 1);

    std::vector<OrderId> active_ids;
    active_ids.reserve(num_ops / 2);

    OrderId next_id = 1;

    for (std::size_t i = 0; i < num_ops; ++i) {
        const int op = op_dist(rng);

        if (op < 45 || active_ids.empty()) {
            const OrderId id = next_id++;
            active_ids.push_back(id);
            events.push_back(OrderEvent::make_add(OrderRequest{
                .id        = id,
                .price     = price_dist(rng),
                .qty       = qty_dist(rng),
                .timestamp = i,
                .side      = side_dist(rng) == 0 ? Side::Buy : Side::Sell,
                .type      = OrderType::Limit,
            }));
        } else if (op < 85) {
            std::uniform_int_distribution<std::size_t> idx_dist(0, active_ids.size() - 1);
            const std::size_t idx = idx_dist(rng);
            const OrderId id = active_ids[idx];
            active_ids[idx] = active_ids.back();
            active_ids.pop_back();
            events.push_back(OrderEvent::make_cancel(id));
        } else if (op < 95) {
            std::uniform_int_distribution<std::size_t> idx_dist(0, active_ids.size() - 1);
            const OrderId id = active_ids[idx_dist(rng)];
            events.push_back(OrderEvent::make_modify(id, price_dist(rng), qty_dist(rng)));
        } else {
            events.push_back(OrderEvent::make_add(OrderRequest{
                .id        = next_id++,
                .price     = 0,
                .qty       = qty_dist(rng),
                .timestamp = i,
                .side      = side_dist(rng) == 0 ? Side::Buy : Side::Sell,
                .type      = OrderType::Market,
            }));
        }
    }

    return events;
}

inline void replay_event(lob::IOrderBook& book, const OrderEvent& ev,
                         std::vector<Trade>& trades) {
    trades.clear();
    switch (ev.type) {
        case EventType::Add:
            book.add_order(ev.req, trades);
            break;
        case EventType::Cancel:
            (void)book.cancel_order(ev.req.id);
            break;
        case EventType::Modify:
            (void)book.modify_order(ev.req.id, ev.req.price, ev.req.qty, trades);
            break;
        case EventType::Shutdown:
            break;
    }
}

}  // namespace lob::bench
