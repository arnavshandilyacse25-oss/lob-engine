#include "lob/naive_order_book.hpp"

#include <algorithm>

namespace lob {

template <typename OppositeMap>
void NaiveOrderBook::match_against(OppositeMap& opposite_book, const OrderRequest& req,
                                   Qty& remaining, std::vector<Trade>& trades) {
    while (remaining > 0 && !opposite_book.empty()) {
        auto level_it = opposite_book.begin();
        const Price level_price = level_it->first;

        if (req.type == OrderType::Limit) {
            const bool crosses = (req.side == Side::Buy)
                                     ? (req.price >= level_price)
                                     : (req.price <= level_price);
            if (!crosses) {
                break;
            }
        }

        PriceLevel& level = level_it->second;
        while (remaining > 0 && !level.orders.empty()) {
            Order& maker = level.orders.front();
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
                orders_.erase(maker.id);
                level.orders.pop_front();
            }
        }

        if (level.orders.empty()) {
            opposite_book.erase(level_it);
        }
    }
}

template <typename SideMap>
void NaiveOrderBook::rest_order(SideMap& side_book, const OrderRequest& req, Qty qty) {
    PriceLevel& level = side_book[req.price];
    level.orders.push_back(Order{
        .id        = req.id,
        .price     = req.price,
        .qty       = qty,
        .timestamp = req.timestamp,
        .side      = req.side,
    });
    level.total_volume += qty;

    auto iter = std::prev(level.orders.end());
    orders_.emplace(req.id, OrderLocation{
                                .side  = req.side,
                                .price = req.price,
                                .iter  = iter,
                            });
}

template <typename SideMap>
void NaiveOrderBook::erase_order(SideMap& side_book, const OrderLocation& loc) {
    auto level_it = side_book.find(loc.price);
    PriceLevel& level = level_it->second;
    level.total_volume -= loc.iter->qty;
    level.orders.erase(loc.iter);
    if (level.orders.empty()) {
        side_book.erase(level_it);
    }
}

void NaiveOrderBook::add_order(const OrderRequest& req, std::vector<Trade>& trades) {
    if (req.qty == 0 || orders_.contains(req.id)) {
        return;
    }

    Qty remaining = req.qty;
    if (req.side == Side::Buy) {
        match_against(asks_, req, remaining, trades);
        if (remaining > 0 && req.type == OrderType::Limit) {
            rest_order(bids_, req, remaining);
        }
    } else {
        match_against(bids_, req, remaining, trades);
        if (remaining > 0 && req.type == OrderType::Limit) {
            rest_order(asks_, req, remaining);
        }
    }
}

bool NaiveOrderBook::cancel_order(OrderId id) {
    auto it = orders_.find(id);
    if (it == orders_.end()) {
        return false;
    }

    const OrderLocation loc = it->second;
    if (loc.side == Side::Buy) {
        erase_order(bids_, loc);
    } else {
        erase_order(asks_, loc);
    }
    orders_.erase(it);
    return true;
}

bool NaiveOrderBook::modify_order(OrderId id, Price new_price, Qty new_qty,
                                  std::vector<Trade>& trades) {
    auto it = orders_.find(id);
    if (it == orders_.end()) {
        return false;
    }

    if (new_qty == 0) {
        return cancel_order(id);
    }

    OrderLocation& loc = it->second;
    Order& order = *loc.iter;

    // Decreasing (or unchanged) qty at the same price preserves FIFO time priority.
    if (new_price == order.price && new_qty <= order.qty) {
        const Qty delta = order.qty - new_qty;
        if (delta > 0) {
            order.qty = new_qty;
            if (loc.side == Side::Buy) {
                bids_.find(loc.price)->second.total_volume -= delta;
            } else {
                asks_.find(loc.price)->second.total_volume -= delta;
            }
        }
        return true;
    }

    // Price change or quantity increase: cancel-and-replace (loses time priority).
    const OrderRequest replacement{
        .id        = order.id,
        .price     = new_price,
        .qty       = new_qty,
        .timestamp = order.timestamp,
        .side      = order.side,
        .type      = OrderType::Limit,
    };

    cancel_order(id);
    add_order(replacement, trades);
    return true;
}

std::optional<Price> NaiveOrderBook::best_bid() const noexcept {
    if (bids_.empty()) {
        return std::nullopt;
    }
    return bids_.begin()->first;
}

std::optional<Price> NaiveOrderBook::best_ask() const noexcept {
    if (asks_.empty()) {
        return std::nullopt;
    }
    return asks_.begin()->first;
}

Qty NaiveOrderBook::volume_at_price(Side side, Price price) const noexcept {
    if (side == Side::Buy) {
        auto it = bids_.find(price);
        return (it != bids_.end()) ? it->second.total_volume : 0;
    }
    auto it = asks_.find(price);
    return (it != asks_.end()) ? it->second.total_volume : 0;
}

}  // namespace lob
