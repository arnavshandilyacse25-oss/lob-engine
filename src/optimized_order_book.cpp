#include "lob/optimized_order_book.hpp"

#include <algorithm>
#include <bit>
#include <cassert>

namespace lob {

namespace {

[[nodiscard]] std::size_t next_power_of_two(std::size_t n) noexcept {
    std::size_t p = 1;
    while (p < n) {
        p <<= 1;
    }
    return p;
}

}  // namespace

OptimizedOrderBook::OptimizedOrderBook(Price min_price, Price max_price, std::size_t max_orders)
    : min_price_(min_price),
      max_price_(max_price),
      num_levels_(static_cast<std::size_t>(max_price - min_price) + 1u),
      bids_(num_levels_),
      asks_(num_levels_),
      bid_bitmap_((num_levels_ + 63u) >> 6, 0),
      ask_bitmap_((num_levels_ + 63u) >> 6, 0),
      pool_(max_orders) {
    assert(min_price <= max_price);
    assert(max_orders > 0);
    assert(max_orders < static_cast<std::size_t>(kNullIdx));

    // Build contiguous O(1) free-list across the slab pool
    for (std::size_t i = 0; i + 1 < max_orders; ++i) {
        pool_[i].next = static_cast<std::uint32_t>(i + 1);
    }
    pool_[max_orders - 1].next = kNullIdx;
    free_head_ = 0;

    // Pre-allocate lookup table at <= 0.5 load factor for consistent O(1) probing
    const std::size_t table_size = next_power_of_two(std::max<std::size_t>(16, max_orders * 2));
    lookup_.resize(table_size);
    lookup_mask_ = table_size - 1;
}

std::uint32_t OptimizedOrderBook::allocate_node() noexcept {
    if (free_head_ == kNullIdx) {
        return kNullIdx;
    }
    const std::uint32_t idx = free_head_;
    free_head_ = pool_[idx].next;
    return idx;
}

void OptimizedOrderBook::release_node(std::uint32_t idx) noexcept {
    pool_[idx].next = free_head_;
    free_head_ = idx;
}

std::size_t OptimizedOrderBook::hash_id(OrderId id) noexcept {
    // Fast splitmix64-style mixing for both sequential and sparse OrderIds
    id ^= id >> 30;
    id *= 0xbf58476d1ce4e5b9ULL;
    id ^= id >> 27;
    return static_cast<std::size_t>(id);
}

std::uint32_t OptimizedOrderBook::lookup_find(OrderId id) const noexcept {
    std::size_t pos = hash_id(id) & lookup_mask_;
    while (lookup_[pos].node_idx != kNullIdx) {
        if (lookup_[pos].id == id) {
            return lookup_[pos].node_idx;
        }
        pos = (pos + 1) & lookup_mask_;
    }
    return kNullIdx;
}

void OptimizedOrderBook::lookup_insert(OrderId id, std::uint32_t node_idx) noexcept {
    std::size_t pos = hash_id(id) & lookup_mask_;
    while (lookup_[pos].node_idx != kNullIdx) {
        pos = (pos + 1) & lookup_mask_;
    }
    lookup_[pos] = LookupSlot{.id = id, .node_idx = node_idx};
}

void OptimizedOrderBook::lookup_erase(OrderId id) noexcept {
    std::size_t pos = hash_id(id) & lookup_mask_;
    while (lookup_[pos].node_idx != kNullIdx && lookup_[pos].id != id) {
        pos = (pos + 1) & lookup_mask_;
    }
    if (lookup_[pos].node_idx == kNullIdx) {
        return;
    }

    // Tombstone-free backward-shift deletion (linear probing)
    std::size_t empty = pos;
    std::size_t j = (pos + 1) & lookup_mask_;
    while (lookup_[j].node_idx != kNullIdx) {
        const std::size_t home = hash_id(lookup_[j].id) & lookup_mask_;
        if (((empty - home) & lookup_mask_) < ((j - home) & lookup_mask_)) {
            lookup_[empty] = lookup_[j];
            empty = j;
        }
        j = (j + 1) & lookup_mask_;
    }
    lookup_[empty].node_idx = kNullIdx;
}

void OptimizedOrderBook::push_back(PriceLevel& level, std::uint32_t idx) noexcept {
    OrderNode& node = pool_[idx];
    node.prev = level.tail;
    node.next = kNullIdx;

    if (level.tail != kNullIdx) {
        pool_[level.tail].next = idx;
    } else {
        level.head = idx;
    }
    level.tail = idx;
    level.total_volume += node.qty;
}

void OptimizedOrderBook::unlink(PriceLevel& level, std::uint32_t idx) noexcept {
    const OrderNode& node = pool_[idx];
    if (node.prev != kNullIdx) {
        pool_[node.prev].next = node.next;
    } else {
        level.head = node.next;
    }
    if (node.next != kNullIdx) {
        pool_[node.next].prev = node.prev;
    } else {
        level.tail = node.prev;
    }
    level.total_volume -= node.qty;
}

void OptimizedOrderBook::advance_best_bid() noexcept {
    if (best_bid_idx_ == kNullIdx) {
        return;
    }
    std::size_t word_idx = best_bid_idx_ >> 6;
    const unsigned bit   = best_bid_idx_ & 63u;
    const std::uint64_t top_mask =
        (bit == 63u) ? ~std::uint64_t{0} : ((std::uint64_t{1} << (bit + 1u)) - 1u);
    std::uint64_t w = bid_bitmap_[word_idx] & top_mask;
    for (;;) {
        if (w != 0) {
            const unsigned highest = 63u - static_cast<unsigned>(std::countl_zero(w));
            best_bid_idx_ = static_cast<std::uint32_t>((word_idx << 6) | highest);
            return;
        }
        if (word_idx == 0) {
            best_bid_idx_ = kNullIdx;
            return;
        }
        w = bid_bitmap_[--word_idx];
    }
}

void OptimizedOrderBook::advance_best_ask() noexcept {
    if (best_ask_idx_ == kNullIdx) {
        return;
    }
    std::size_t word_idx = best_ask_idx_ >> 6;
    const unsigned bit   = best_ask_idx_ & 63u;
    const std::uint64_t low_mask = ~((std::uint64_t{1} << bit) - 1u);
    std::uint64_t w = ask_bitmap_[word_idx] & low_mask;
    const std::size_t num_words = ask_bitmap_.size();
    for (;;) {
        if (w != 0) {
            const unsigned lowest = static_cast<unsigned>(std::countr_zero(w));
            const std::uint32_t candidate =
                static_cast<std::uint32_t>((word_idx << 6) | lowest);
            best_ask_idx_ =
                (static_cast<std::size_t>(candidate) < num_levels_) ? candidate : kNullIdx;
            return;
        }
        if (++word_idx >= num_words) {
            best_ask_idx_ = kNullIdx;
            return;
        }
        w = ask_bitmap_[word_idx];
    }
}

void OptimizedOrderBook::match_buy(const OrderRequest& req, Qty& remaining,
                                   std::vector<Trade>& trades) {
    while (remaining > 0 && best_ask_idx_ != kNullIdx) {
        const Price level_price = min_price_ + best_ask_idx_;
        if (req.type == OrderType::Limit && req.price < level_price) {
            break;
        }

        PriceLevel& level = asks_[best_ask_idx_];
        while (remaining > 0 && level.head != kNullIdx) {
            const std::uint32_t maker_idx = level.head;
            OrderNode& maker = pool_[maker_idx];
            const Qty fill_qty = std::min(remaining, maker.qty);

            trades.push_back(Trade{
                .maker_order_id = maker.id,
                .taker_order_id = req.id,
                .price          = maker.price,
                .qty            = fill_qty,
                .timestamp      = req.timestamp,
                .taker_side     = req.side,
            });

            remaining -= fill_qty;
            maker.qty -= fill_qty;
            level.total_volume -= fill_qty;

            if (maker.qty == 0) {
                lookup_erase(maker.id);
                level.head = maker.next;
                if (level.head != kNullIdx) {
                    pool_[level.head].prev = kNullIdx;
                } else {
                    level.tail = kNullIdx;
                }
                release_node(maker_idx);
            }
        }

        if (level.head == kNullIdx) {
            clear_bit(ask_bitmap_, best_ask_idx_);
            advance_best_ask();
        }
    }
}

void OptimizedOrderBook::match_sell(const OrderRequest& req, Qty& remaining,
                                    std::vector<Trade>& trades) {
    while (remaining > 0 && best_bid_idx_ != kNullIdx) {
        const Price level_price = min_price_ + best_bid_idx_;
        if (req.type == OrderType::Limit && req.price > level_price) {
            break;
        }

        PriceLevel& level = bids_[best_bid_idx_];
        while (remaining > 0 && level.head != kNullIdx) {
            const std::uint32_t maker_idx = level.head;
            OrderNode& maker = pool_[maker_idx];
            const Qty fill_qty = std::min(remaining, maker.qty);

            trades.push_back(Trade{
                .maker_order_id = maker.id,
                .taker_order_id = req.id,
                .price          = maker.price,
                .qty            = fill_qty,
                .timestamp      = req.timestamp,
                .taker_side     = req.side,
            });

            remaining -= fill_qty;
            maker.qty -= fill_qty;
            level.total_volume -= fill_qty;

            if (maker.qty == 0) {
                lookup_erase(maker.id);
                level.head = maker.next;
                if (level.head != kNullIdx) {
                    pool_[level.head].prev = kNullIdx;
                } else {
                    level.tail = kNullIdx;
                }
                release_node(maker_idx);
            }
        }

        if (level.head == kNullIdx) {
            clear_bit(bid_bitmap_, best_bid_idx_);
            advance_best_bid();
        }
    }
}

void OptimizedOrderBook::rest_order(const OrderRequest& req, Qty qty) noexcept {
    const std::uint32_t idx = allocate_node();
    if (idx == kNullIdx) {
        return;  // Slab pool exhausted
    }

    OrderNode& node = pool_[idx];
    node.id        = req.id;
    node.timestamp = req.timestamp;
    node.price     = req.price;
    node.qty       = qty;
    node.side      = req.side;

    const std::uint32_t level_idx = req.price - min_price_;
    if (req.side == Side::Buy) {
        if (bids_[level_idx].head == kNullIdx) {
            set_bit(bid_bitmap_, level_idx);
        }
        push_back(bids_[level_idx], idx);
        if (best_bid_idx_ == kNullIdx || level_idx > best_bid_idx_) {
            best_bid_idx_ = level_idx;
        }
    } else {
        if (asks_[level_idx].head == kNullIdx) {
            set_bit(ask_bitmap_, level_idx);
        }
        push_back(asks_[level_idx], idx);
        if (best_ask_idx_ == kNullIdx || level_idx < best_ask_idx_) {
            best_ask_idx_ = level_idx;
        }
    }

    lookup_insert(req.id, idx);
}

void OptimizedOrderBook::add_order(const OrderRequest& req, std::vector<Trade>& trades) {
    if (req.qty == 0) {
        return;
    }
    if (req.type == OrderType::Limit && !in_price_range(req.price)) {
        return;
    }
    if (lookup_find(req.id) != kNullIdx) {
        return;
    }

    Qty remaining = req.qty;
    if (req.side == Side::Buy) {
        match_buy(req, remaining, trades);
    } else {
        match_sell(req, remaining, trades);
    }

    if (remaining > 0 && req.type == OrderType::Limit) {
        rest_order(req, remaining);
    }
}

bool OptimizedOrderBook::cancel_order(OrderId id) {
    const std::uint32_t node_idx = lookup_find(id);
    if (node_idx == kNullIdx) {
        return false;
    }

    const OrderNode& node = pool_[node_idx];
    const std::uint32_t level_idx = node.price - min_price_;
    const Side side = node.side;

    lookup_erase(id);
    if (side == Side::Buy) {
        unlink(bids_[level_idx], node_idx);
        if (bids_[level_idx].total_volume == 0) {
            clear_bit(bid_bitmap_, level_idx);
            if (level_idx == best_bid_idx_) {
                advance_best_bid();
            }
        }
    } else {
        unlink(asks_[level_idx], node_idx);
        if (asks_[level_idx].total_volume == 0) {
            clear_bit(ask_bitmap_, level_idx);
            if (level_idx == best_ask_idx_) {
                advance_best_ask();
            }
        }
    }
    release_node(node_idx);
    return true;
}

bool OptimizedOrderBook::modify_order(OrderId id, Price new_price, Qty new_qty,
                                      std::vector<Trade>& trades) {
    const std::uint32_t node_idx = lookup_find(id);
    if (node_idx == kNullIdx) {
        return false;
    }

    if (new_qty == 0) {
        return cancel_order(id);
    }

    OrderNode& node = pool_[node_idx];

    // Decreasing (or unchanged) qty at the same price preserves FIFO time priority.
    if (new_price == node.price && new_qty <= node.qty) {
        const Qty delta = node.qty - new_qty;
        if (delta > 0) {
            node.qty = new_qty;
            const std::uint32_t level_idx = node.price - min_price_;
            if (node.side == Side::Buy) {
                bids_[level_idx].total_volume -= delta;
            } else {
                asks_[level_idx].total_volume -= delta;
            }
        }
        return true;
    }

    if (!in_price_range(new_price)) {
        return false;
    }

    // Price change or quantity increase: cancel-and-replace (loses time priority).
    const OrderRequest replacement{
        .id        = node.id,
        .price     = new_price,
        .qty       = new_qty,
        .timestamp = node.timestamp,
        .side      = node.side,
        .type      = OrderType::Limit,
    };

    cancel_order(id);
    add_order(replacement, trades);
    return true;
}

std::optional<Price> OptimizedOrderBook::best_bid() const noexcept {
    if (best_bid_idx_ == kNullIdx) {
        return std::nullopt;
    }
    return min_price_ + best_bid_idx_;
}

std::optional<Price> OptimizedOrderBook::best_ask() const noexcept {
    if (best_ask_idx_ == kNullIdx) {
        return std::nullopt;
    }
    return min_price_ + best_ask_idx_;
}

Qty OptimizedOrderBook::volume_at_price(Side side, Price price) const noexcept {
    if (!in_price_range(price)) {
        return 0;
    }
    const std::uint32_t level_idx = price - min_price_;
    return (side == Side::Buy) ? bids_[level_idx].total_volume : asks_[level_idx].total_volume;
}

}  // namespace lob
