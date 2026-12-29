#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "lob/matching_engine.hpp"
#include "lob/types.hpp"

namespace lob::itch {

/**
 * Zero-copy Nasdaq ITCH 5.0-style binary message codec (big-endian network byte order).
 *
 * Supported fixed-size message formats:
 *   'A' (AddOrder):     [type:1][order_id:8][timestamp:8][price:4][qty:4][side:1] = 26 bytes
 *   'X' (OrderCancel):  [type:1][order_id:8]                                      =  9 bytes
 *   'U' (OrderReplace): [type:1][order_id:8][new_price:4][new_qty:4]              = 17 bytes
 *   'M' (MarketOrder):  [type:1][order_id:8][timestamp:8][qty:4][side:1]          = 22 bytes
 *
 * Side byte encoding: 'B' (0x42) = Side::Buy, 'S' (0x53) = Side::Sell.
 */

inline constexpr std::byte kMsgAddOrder     = std::byte{'A'};
inline constexpr std::byte kMsgOrderCancel  = std::byte{'X'};
inline constexpr std::byte kMsgOrderReplace = std::byte{'U'};
inline constexpr std::byte kMsgMarketOrder  = std::byte{'M'};

inline constexpr std::size_t kSizeAddOrder     = 26;
inline constexpr std::size_t kSizeOrderCancel  = 9;
inline constexpr std::size_t kSizeOrderReplace = 17;
inline constexpr std::size_t kSizeMarketOrder  = 22;

inline constexpr std::byte kSideBuy  = std::byte{'B'};
inline constexpr std::byte kSideSell = std::byte{'S'};

enum class ParseStatus : std::uint8_t {
    Ok             = 0,
    NeedMoreData   = 1,
    InvalidMessage = 2
};

namespace detail {

[[nodiscard]] constexpr std::uint32_t read_be32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[0])) << 24) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[1])) << 16) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[2])) << 8) |
           static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(p[3]));
}

[[nodiscard]] constexpr std::uint64_t read_be64(const std::byte* p) noexcept {
    return (static_cast<std::uint64_t>(read_be32(p)) << 32) |
           static_cast<std::uint64_t>(read_be32(p + 4));
}

constexpr void write_be32(std::byte* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::byte>((v >> 24) & 0xFFu);
    p[1] = static_cast<std::byte>((v >> 16) & 0xFFu);
    p[2] = static_cast<std::byte>((v >> 8) & 0xFFu);
    p[3] = static_cast<std::byte>(v & 0xFFu);
}

constexpr void write_be64(std::byte* p, std::uint64_t v) noexcept {
    write_be32(p, static_cast<std::uint32_t>(v >> 32));
    write_be32(p + 4, static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
}

[[nodiscard]] constexpr bool decode_side(std::byte b, Side& out) noexcept {
    if (b == kSideBuy) {
        out = Side::Buy;
        return true;
    }
    if (b == kSideSell) {
        out = Side::Sell;
        return true;
    }
    return false;
}

[[nodiscard]] constexpr std::byte encode_side(Side s) noexcept {
    return (s == Side::Buy) ? kSideBuy : kSideSell;
}

}  // namespace detail

/**
 * Parse the next binary message from `stream` into `out` with zero heap allocations.
 * On ParseStatus::Ok, `stream` is advanced past the consumed message.
 * On NeedMoreData or InvalidMessage, `stream` is left unchanged.
 */
[[nodiscard]] inline ParseStatus parse_next(std::span<const std::byte>& stream,
                                            OrderEvent& out) noexcept {
    if (stream.empty()) {
        return ParseStatus::NeedMoreData;
    }

    const std::byte msg_type = stream[0];
    const std::byte* data    = stream.data();

    switch (msg_type) {
        case kMsgAddOrder: {
            if (stream.size() < kSizeAddOrder) {
                return ParseStatus::NeedMoreData;
            }
            Side side{};
            if (!detail::decode_side(data[25], side)) {
                return ParseStatus::InvalidMessage;
            }
            out = OrderEvent::make_add(OrderRequest{
                .id        = detail::read_be64(data + 1),
                .price     = detail::read_be32(data + 17),
                .qty       = detail::read_be32(data + 21),
                .timestamp = detail::read_be64(data + 9),
                .side      = side,
                .type      = OrderType::Limit,
            });
            stream = stream.subspan(kSizeAddOrder);
            return ParseStatus::Ok;
        }
        case kMsgOrderCancel: {
            if (stream.size() < kSizeOrderCancel) {
                return ParseStatus::NeedMoreData;
            }
            out = OrderEvent::make_cancel(detail::read_be64(data + 1));
            stream = stream.subspan(kSizeOrderCancel);
            return ParseStatus::Ok;
        }
        case kMsgOrderReplace: {
            if (stream.size() < kSizeOrderReplace) {
                return ParseStatus::NeedMoreData;
            }
            out = OrderEvent::make_modify(
                detail::read_be64(data + 1),
                detail::read_be32(data + 9),
                detail::read_be32(data + 13));
            stream = stream.subspan(kSizeOrderReplace);
            return ParseStatus::Ok;
        }
        case kMsgMarketOrder: {
            if (stream.size() < kSizeMarketOrder) {
                return ParseStatus::NeedMoreData;
            }
            Side side{};
            if (!detail::decode_side(data[21], side)) {
                return ParseStatus::InvalidMessage;
            }
            out = OrderEvent::make_add(OrderRequest{
                .id        = detail::read_be64(data + 1),
                .price     = 0,
                .qty       = detail::read_be32(data + 17),
                .timestamp = detail::read_be64(data + 9),
                .side      = side,
                .type      = OrderType::Market,
            });
            stream = stream.subspan(kSizeMarketOrder);
            return ParseStatus::Ok;
        }
        default:
            return ParseStatus::InvalidMessage;
    }
}

/** Encode an AddOrder ('A') message into `dst`. Returns bytes written, or 0 if too small. */
[[nodiscard]] inline std::size_t encode_add(std::span<std::byte> dst,
                                            const OrderRequest& req) noexcept {
    if (dst.size() < kSizeAddOrder) {
        return 0;
    }
    dst[0] = kMsgAddOrder;
    detail::write_be64(dst.data() + 1, req.id);
    detail::write_be64(dst.data() + 9, req.timestamp);
    detail::write_be32(dst.data() + 17, req.price);
    detail::write_be32(dst.data() + 21, req.qty);
    dst[25] = detail::encode_side(req.side);
    return kSizeAddOrder;
}

/** Encode an OrderCancel ('X') message into `dst`. Returns bytes written, or 0 if too small. */
[[nodiscard]] inline std::size_t encode_cancel(std::span<std::byte> dst,
                                               OrderId id) noexcept {
    if (dst.size() < kSizeOrderCancel) {
        return 0;
    }
    dst[0] = kMsgOrderCancel;
    detail::write_be64(dst.data() + 1, id);
    return kSizeOrderCancel;
}

/** Encode an OrderReplace ('U') message into `dst`. Returns bytes written, or 0 if too small. */
[[nodiscard]] inline std::size_t encode_replace(std::span<std::byte> dst,
                                                OrderId id,
                                                Price new_price,
                                                Qty new_qty) noexcept {
    if (dst.size() < kSizeOrderReplace) {
        return 0;
    }
    dst[0] = kMsgOrderReplace;
    detail::write_be64(dst.data() + 1, id);
    detail::write_be32(dst.data() + 9, new_price);
    detail::write_be32(dst.data() + 13, new_qty);
    return kSizeOrderReplace;
}

/** Encode a MarketOrder ('M') message into `dst`. Returns bytes written, or 0 if too small. */
[[nodiscard]] inline std::size_t encode_market(std::span<std::byte> dst,
                                               const OrderRequest& req) noexcept {
    if (dst.size() < kSizeMarketOrder) {
        return 0;
    }
    dst[0] = kMsgMarketOrder;
    detail::write_be64(dst.data() + 1, req.id);
    detail::write_be64(dst.data() + 9, req.timestamp);
    detail::write_be32(dst.data() + 17, req.qty);
    dst[21] = detail::encode_side(req.side);
    return kSizeMarketOrder;
}

}  // namespace lob::itch
