#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/types.hpp"

namespace lob {

/**
 * Hardware-optimized Limit Order Book implementation.
 *
 * Design highlights (zero hot-path heap allocations after construction):
 *  - Contiguous slab/arena memory pool (std::vector<OrderNode>) with O(1) free-list.
 *  - Intrusive doubly-linked lists using compact 32-bit pool indices per price level.
 *  - Flat tick-indexed price arrays for bids and asks with word-level active-level
 *    bitmaps (std::countl_zero / std::countr_zero) for fast best bid/ask advancement.
 *  - Pre-allocated open-addressing order lookup table with tombstone-free backward-shift
 *    deletion (linear probing; supports arbitrary 64-bit OrderIds).
 */
class OptimizedOrderBook final : public IOrderBook {
public:
    static constexpr Price       kDefaultMinPrice  = 0;
    static constexpr Price       kDefaultMaxPrice  = 100'000;
    static constexpr std::size_t kDefaultMaxOrders = 1'000'000;

    explicit OptimizedOrderBook(Price min_price = kDefaultMinPrice,
                                Price max_price = kDefaultMaxPrice,
                                std::size_t max_orders = kDefaultMaxOrders);

    void add_order(const OrderRequest& req, std::vector<Trade>& trades) override;
    bool cancel_order(OrderId id) override;
    bool modify_order(OrderId id, Price new_price, Qty new_qty, std::vector<Trade>& trades) override;

    [[nodiscard]] std::optional<Price> best_bid() const noexcept override;
    [[nodiscard]] std::optional<Price> best_ask() const noexcept override;
    [[nodiscard]] Qty volume_at_price(Side side, Price price) const noexcept override;

private:
    static constexpr std::uint32_t kNullIdx = std::numeric_limits<std::uint32_t>::max();

    struct OrderNode {
        OrderId       id{};
        Timestamp     timestamp{};
        Price         price{};
        Qty           qty{};
        std::uint32_t prev{kNullIdx};
        std::uint32_t next{kNullIdx};
        Side          side{Side::Buy};
    };

    struct PriceLevel {
        std::uint32_t head{kNullIdx};
        std::uint32_t tail{kNullIdx};
        Qty           total_volume{0};
    };

    struct LookupSlot {
        OrderId       id{};
        std::uint32_t node_idx{kNullIdx};  // kNullIdx marks an empty slot
    };

    // Pool management (O(1) intrusive free-list over pool_[].next)
    [[nodiscard]] std::uint32_t allocate_node() noexcept;
    void release_node(std::uint32_t idx) noexcept;

    // Open-addressing hash table with tombstone-free backward-shift deletion (linear probing)
    [[nodiscard]] static std::size_t hash_id(OrderId id) noexcept;
    [[nodiscard]] std::uint32_t lookup_find(OrderId id) const noexcept;
    void lookup_insert(OrderId id, std::uint32_t node_idx) noexcept;
    void lookup_erase(OrderId id) noexcept;

    // Intrusive doubly-linked list helpers
    void push_back(PriceLevel& level, std::uint32_t idx) noexcept;
    void unlink(PriceLevel& level, std::uint32_t idx) noexcept;

    // Active-level bitmap & best-price maintenance (64 ticks per word)
    static void set_bit(std::vector<std::uint64_t>& bitmap, std::uint32_t idx) noexcept {
        bitmap[idx >> 6] |= (std::uint64_t{1} << (idx & 63u));
    }
    static void clear_bit(std::vector<std::uint64_t>& bitmap, std::uint32_t idx) noexcept {
        bitmap[idx >> 6] &= ~(std::uint64_t{1} << (idx & 63u));
    }
    void advance_best_bid() noexcept;
    void advance_best_ask() noexcept;

    // Matching & resting helpers
    void match_buy(const OrderRequest& req, Qty& remaining, std::vector<Trade>& trades);
    void match_sell(const OrderRequest& req, Qty& remaining, std::vector<Trade>& trades);
    void rest_order(const OrderRequest& req, Qty qty) noexcept;

    [[nodiscard]] bool in_price_range(Price price) const noexcept {
        return price >= min_price_ && price <= max_price_;
    }

    Price       min_price_;
    Price       max_price_;
    std::size_t num_levels_;

    std::vector<PriceLevel>    bids_;
    std::vector<PriceLevel>    asks_;
    std::vector<std::uint64_t> bid_bitmap_;
    std::vector<std::uint64_t> ask_bitmap_;
    std::uint32_t              best_bid_idx_{kNullIdx};
    std::uint32_t              best_ask_idx_{kNullIdx};

    std::vector<OrderNode>  pool_;
    std::uint32_t           free_head_{kNullIdx};

    std::vector<LookupSlot> lookup_;
    std::size_t             lookup_mask_{0};
};

}  // namespace lob
