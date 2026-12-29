#pragma once

#include <optional>
#include <vector>

#include "lob/types.hpp"

namespace lob {

/**
 * Common interface for all Limit Order Book implementations.
 *
 * Allows swapping Naive and Hardware-Optimized books into identical
 * unit test, differential fuzzing, and benchmarking harnesses.
 */
class IOrderBook {
public:
    virtual ~IOrderBook() = default;

    /**
     * Submit a new Limit or Market order to the book.
     * Any resulting executions are appended to `trades` in match order.
     */
    virtual void add_order(const OrderRequest& req, std::vector<Trade>& trades) = 0;

    /**
     * Cancel an existing resting order by ID.
     * Returns true if the order was found and removed, false otherwise.
     */
    virtual bool cancel_order(OrderId id) = 0;

    /**
     * Modify an existing resting order's price and/or quantity.
     * Resulting executions (if the new price crosses the spread) are appended to `trades`.
     * Returns true if the order was found and modified, false otherwise.
     */
    virtual bool modify_order(OrderId id, Price new_price, Qty new_qty, std::vector<Trade>& trades) = 0;

    /** Return the highest active bid price, or std::nullopt if the bid side is empty. */
    [[nodiscard]] virtual std::optional<Price> best_bid() const noexcept = 0;

    /** Return the lowest active ask price, or std::nullopt if the ask side is empty. */
    [[nodiscard]] virtual std::optional<Price> best_ask() const noexcept = 0;

    /** Return the total resting quantity on `side` at `price` (0 if none). */
    [[nodiscard]] virtual Qty volume_at_price(Side side, Price price) const noexcept = 0;
};

}  // namespace lob
