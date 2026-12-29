#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "lob/itch_parser.hpp"
#include "lob/optimized_order_book.hpp"

TEST(ItchParserTest, RoundTripAddOrder) {
    std::array<std::byte, lob::itch::kSizeAddOrder> buf{};
    const lob::OrderRequest orig{
        .id        = 0x0102030405060708ULL,
        .price     = 10050,
        .qty       = 250,
        .timestamp = 987654321ULL,
        .side      = lob::Side::Sell,
        .type      = lob::OrderType::Limit,
    };

    ASSERT_EQ(lob::itch::encode_add(buf, orig), lob::itch::kSizeAddOrder);

    std::span<const std::byte> stream{buf};
    lob::OrderEvent ev{};
    ASSERT_EQ(lob::itch::parse_next(stream, ev), lob::itch::ParseStatus::Ok);
    EXPECT_TRUE(stream.empty());
    EXPECT_EQ(ev.type, lob::EventType::Add);
    EXPECT_EQ(ev.req, orig);
}

TEST(ItchParserTest, RoundTripCancelAndReplace) {
    std::array<std::byte, lob::itch::kSizeOrderCancel> cancel_buf{};
    ASSERT_EQ(lob::itch::encode_cancel(cancel_buf, 424242ULL), lob::itch::kSizeOrderCancel);

    std::span<const std::byte> s1{cancel_buf};
    lob::OrderEvent ev{};
    ASSERT_EQ(lob::itch::parse_next(s1, ev), lob::itch::ParseStatus::Ok);
    EXPECT_TRUE(s1.empty());
    EXPECT_EQ(ev.type, lob::EventType::Cancel);
    EXPECT_EQ(ev.req.id, 424242ULL);

    std::array<std::byte, lob::itch::kSizeOrderReplace> replace_buf{};
    ASSERT_EQ(lob::itch::encode_replace(replace_buf, 77ULL, 10200, 99),
              lob::itch::kSizeOrderReplace);

    std::span<const std::byte> s2{replace_buf};
    ASSERT_EQ(lob::itch::parse_next(s2, ev), lob::itch::ParseStatus::Ok);
    EXPECT_TRUE(s2.empty());
    EXPECT_EQ(ev.type, lob::EventType::Modify);
    EXPECT_EQ(ev.req.id, 77ULL);
    EXPECT_EQ(ev.req.price, 10200u);
    EXPECT_EQ(ev.req.qty, 99u);
}

TEST(ItchParserTest, RoundTripMarketOrder) {
    std::array<std::byte, lob::itch::kSizeMarketOrder> buf{};
    const lob::OrderRequest orig{
        .id        = 99999ULL,
        .price     = 0,
        .qty       = 150,
        .timestamp = 555555ULL,
        .side      = lob::Side::Buy,
        .type      = lob::OrderType::Market,
    };

    ASSERT_EQ(lob::itch::encode_market(buf, orig), lob::itch::kSizeMarketOrder);

    std::span<const std::byte> stream{buf};
    lob::OrderEvent ev{};
    ASSERT_EQ(lob::itch::parse_next(stream, ev), lob::itch::ParseStatus::Ok);
    EXPECT_TRUE(stream.empty());
    EXPECT_EQ(ev.type, lob::EventType::Add);
    EXPECT_EQ(ev.req, orig);
}

TEST(ItchParserTest, TruncatedAndInvalidBuffersRejected) {
    std::array<std::byte, lob::itch::kSizeAddOrder> add_buf{};
    const lob::OrderRequest req{1, 100, 10, 1, lob::Side::Buy, lob::OrderType::Limit};
    ASSERT_EQ(lob::itch::encode_add(add_buf, req), lob::itch::kSizeAddOrder);

    lob::OrderEvent ev{};

    // Empty stream
    std::span<const std::byte> empty{};
    EXPECT_EQ(lob::itch::parse_next(empty, ev), lob::itch::ParseStatus::NeedMoreData);

    // Truncated AddOrder
    std::span<const std::byte> truncated{add_buf.data(), lob::itch::kSizeAddOrder - 1};
    EXPECT_EQ(lob::itch::parse_next(truncated, ev), lob::itch::ParseStatus::NeedMoreData);
    EXPECT_EQ(truncated.size(), lob::itch::kSizeAddOrder - 1);

    // Invalid side byte
    add_buf[25] = std::byte{'Z'};
    std::span<const std::byte> bad_side{add_buf};
    EXPECT_EQ(lob::itch::parse_next(bad_side, ev), lob::itch::ParseStatus::InvalidMessage);
    EXPECT_EQ(bad_side.size(), add_buf.size());

    // Unknown message type
    std::array<std::byte, 4> unknown{std::byte{'Q'}, std::byte{0}, std::byte{0}, std::byte{0}};
    std::span<const std::byte> bad_type{unknown};
    EXPECT_EQ(lob::itch::parse_next(bad_type, ev), lob::itch::ParseStatus::InvalidMessage);
}

TEST(ItchParserTest, SequentialStreamReplayIntoOrderBook) {
    std::array<std::byte, 256> stream_buf{};
    std::span<std::byte> write_cursor{stream_buf};

    auto advance = [&](std::size_t n) {
        ASSERT_GT(n, 0u);
        write_cursor = write_cursor.subspan(n);
    };

    advance(lob::itch::encode_add(write_cursor, {1, 100, 50, 1, lob::Side::Sell, lob::OrderType::Limit}));
    advance(lob::itch::encode_add(write_cursor, {2, 100, 30, 2, lob::Side::Buy, lob::OrderType::Limit}));
    advance(lob::itch::encode_replace(write_cursor, 1, 100, 10));
    advance(lob::itch::encode_market(write_cursor, {3, 0, 10, 3, lob::Side::Buy, lob::OrderType::Market}));
    advance(lob::itch::encode_cancel(write_cursor, 1));  // Already filled

    const std::size_t total_bytes = stream_buf.size() - write_cursor.size();
    std::span<const std::byte> read_cursor{stream_buf.data(), total_bytes};

    lob::OptimizedOrderBook book{0, 1000, 1024};
    std::vector<lob::Trade> trades;
    lob::OrderEvent ev{};
    std::size_t count = 0;

    while (lob::itch::parse_next(read_cursor, ev) == lob::itch::ParseStatus::Ok) {
        ++count;
        if (ev.type == lob::EventType::Add) {
            book.add_order(ev.req, trades);
        } else if (ev.type == lob::EventType::Cancel) {
            (void)book.cancel_order(ev.req.id);
        } else if (ev.type == lob::EventType::Modify) {
            (void)book.modify_order(ev.req.id, ev.req.price, ev.req.qty, trades);
        }
    }

    EXPECT_TRUE(read_cursor.empty());
    EXPECT_EQ(count, 5u);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].qty, 30u);
    EXPECT_EQ(trades[1].qty, 10u);
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_FALSE(book.best_bid().has_value());
}
