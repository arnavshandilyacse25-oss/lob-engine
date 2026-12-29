#pragma once

#include <cstdint>

namespace lob {

using OrderId = std::uint64_t;
using Price = std::uint32_t; // Integer ticks to avoid floating-point inaccuracy
using Qty = std::uint32_t;
using Timestamp = std::uint64_t;

enum class Side : std::uint8_t {
    Buy = 0,
    Sell = 1
};

enum class OrderType : std::uint8_t {
    Limit = 0,
    Market = 1
};

[[nodiscard]] constexpr Side opposite_side(Side side) noexcept {
    return (side == Side::Buy) ? Side::Sell : Side::Buy;
}

struct OrderRequest {
    OrderId id{};
    Price price{}; // Ignored for OrderType::Market
    Qty qty{};
    Timestamp timestamp{};
    Side side{Side::Buy};
    OrderType type{OrderType::Limit};

    [[nodiscard]] constexpr bool operator==(const OrderRequest &) const noexcept = default;
};

struct Trade {
    OrderId maker_order_id{};
    OrderId taker_order_id{};
    Price price{};
    Qty qty{};
    Timestamp timestamp{};
    Side taker_side{Side::Buy};

    [[nodiscard]] constexpr bool operator==(const Trade &) const noexcept = default;
};

} // namespace lob
