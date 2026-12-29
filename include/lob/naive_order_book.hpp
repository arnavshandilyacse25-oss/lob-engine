#pragma once

#include <functional>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/types.hpp"

namespace lob {

/**
 * Naive baseline Limit Order Book implementation.
 *
 * Uses std::map for price levels (bids descending, asks ascending),
 * std::list per price level for FIFO price-time priority, and
 * std::unordered_map for O(1) average-case order lookup by OrderId.
 */
class NaiveOrderBook final : public IOrderBook {
public:
    void add_order(const OrderRequest& req, std::vector<Trade>& trades) override;
    bool cancel_order(OrderId id) override;
    bool modify_order(OrderId id, Price new_price, Qty new_qty, std::vector<Trade>& trades) override;

    [[nodiscard]] std::optional<Price> best_bid() const noexcept override;
    [[nodiscard]] std::optional<Price> best_ask() const noexcept override;
    [[nodiscard]] Qty volume_at_price(Side side, Price price) const noexcept override;

private:
    struct Order {
        OrderId   id{};
        Price     price{};
        Qty       qty{};
        Timestamp timestamp{};
        Side      side{Side::Buy};
    };

    struct PriceLevel {
        std::list<Order> orders;
        Qty              total_volume{0};
    };

    struct OrderLocation {
        Side                     side{Side::Buy};
        Price                    price{};
        std::list<Order>::iterator iter;
    };

    using BidMap = std::map<Price, PriceLevel, std::greater<Price>>;
    using AskMap = std::map<Price, PriceLevel, std::less<Price>>;

    template <typename OppositeMap>
    void match_against(OppositeMap& opposite_book, const OrderRequest& req,
                       Qty& remaining, std::vector<Trade>& trades);

    template <typename SideMap>
    void rest_order(SideMap& side_book, const OrderRequest& req, Qty qty);

    template <typename SideMap>
    void erase_order(SideMap& side_book, const OrderLocation& loc);

    BidMap bids_;
    AskMap asks_;
    std::unordered_map<OrderId, OrderLocation> orders_;
};

}  // namespace lob
