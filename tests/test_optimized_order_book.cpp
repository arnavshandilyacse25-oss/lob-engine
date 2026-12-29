#include <gtest/gtest.h>

#include <limits>
#include <vector>

#include "lob/optimized_order_book.hpp"

namespace {

class OptimizedOrderBookTest : public ::testing::Test {
protected:
    lob::OptimizedOrderBook book{0, 1000, 1024};
    std::vector<lob::Trade> trades;

    void add(lob::OrderId id, lob::Price price, lob::Qty qty, lob::Side side,
             lob::OrderType type = lob::OrderType::Limit, lob::Timestamp ts = 0) {
        book.add_order({id, price, qty, ts, side, type}, trades);
    }
};

}  // namespace

TEST_F(OptimizedOrderBookTest, EmptyBookQueries) {
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 0u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 100), 0u);
}

TEST_F(OptimizedOrderBookTest, SingleRestingOrders) {
    add(1, 100, 50, lob::Side::Buy);
    add(2, 105, 30, lob::Side::Sell);

    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.best_bid(), 100u);
    EXPECT_EQ(book.best_ask(), 105u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 50u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 105), 30u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 105), 0u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 100), 0u);
}

TEST_F(OptimizedOrderBookTest, ExactFill) {
    add(1, 100, 25, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 100, 25, lob::Side::Buy, lob::OrderType::Limit, 2);

    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].taker_order_id, 2u);
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 25u);
    EXPECT_EQ(trades[0].timestamp, 2u);
    EXPECT_EQ(trades[0].taker_side, lob::Side::Buy);

    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 100), 0u);
}

TEST_F(OptimizedOrderBookTest, PartialFillAggressiveSmaller) {
    add(1, 100, 50, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 102, 20, lob::Side::Buy, lob::OrderType::Limit, 2);

    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 20u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].taker_order_id, 2u);

    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.best_ask(), 100u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 100), 30u);
}

TEST_F(OptimizedOrderBookTest, PartialFillRestingSmaller) {
    add(1, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 98, 50, lob::Side::Sell, lob::OrderType::Limit, 2);

    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 20u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].taker_order_id, 2u);
    EXPECT_EQ(trades[0].taker_side, lob::Side::Sell);

    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.best_ask(), 98u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 98), 30u);
}

TEST_F(OptimizedOrderBookTest, MultiLevelLimitSweep) {
    add(1, 100, 10, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 101, 20, lob::Side::Sell, lob::OrderType::Limit, 2);
    add(3, 102, 30, lob::Side::Sell, lob::OrderType::Limit, 3);

    add(4, 101, 45, lob::Side::Buy, lob::OrderType::Limit, 4);

    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 2u);
    EXPECT_EQ(trades[1].price, 101u);
    EXPECT_EQ(trades[1].qty, 20u);

    EXPECT_EQ(book.best_bid(), 101u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 101), 15u);
    EXPECT_EQ(book.best_ask(), 102u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 102), 30u);
}

TEST_F(OptimizedOrderBookTest, MarketOrderSweepAndDiscardRemainder) {
    add(1, 100, 10, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 102, 15, lob::Side::Sell, lob::OrderType::Limit, 2);

    add(3, 0, 50, lob::Side::Buy, lob::OrderType::Market, 3);

    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 2u);
    EXPECT_EQ(trades[1].price, 102u);
    EXPECT_EQ(trades[1].qty, 15u);

    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(OptimizedOrderBookTest, FifoPriceTimePriority) {
    add(1, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 100, 15, lob::Side::Buy, lob::OrderType::Limit, 2);
    add(3, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 3);

    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 45u);

    add(4, 100, 18, lob::Side::Sell, lob::OrderType::Limit, 4);

    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 2u);
    EXPECT_EQ(trades[1].qty, 8u);

    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 27u);
}

TEST_F(OptimizedOrderBookTest, CancelHeadMiddleTailAndEmptyLevel) {
    add(1, 100, 10, lob::Side::Buy);
    add(2, 100, 20, lob::Side::Buy);
    add(3, 100, 30, lob::Side::Buy);
    add(4, 99, 40, lob::Side::Buy);

    EXPECT_TRUE(book.cancel_order(2));
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 40u);
    EXPECT_EQ(book.best_bid(), 100u);

    EXPECT_TRUE(book.cancel_order(1));
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 30u);
    EXPECT_EQ(book.best_bid(), 100u);

    EXPECT_TRUE(book.cancel_order(3));
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 0u);
    EXPECT_EQ(book.best_bid(), 99u);

    EXPECT_TRUE(book.cancel_order(4));
    EXPECT_FALSE(book.best_bid().has_value());
}

TEST_F(OptimizedOrderBookTest, CancelUnknownAndAlreadyFilled) {
    EXPECT_FALSE(book.cancel_order(999));

    add(1, 100, 10, lob::Side::Sell);
    add(2, 100, 10, lob::Side::Buy);

    EXPECT_FALSE(book.cancel_order(1));
    EXPECT_FALSE(book.cancel_order(2));
}

TEST_F(OptimizedOrderBookTest, ModifyDecreaseQtyPreservesFifo) {
    add(1, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 2);

    EXPECT_TRUE(book.modify_order(1, 100, 10, trades));
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 30u);

    add(3, 100, 12, lob::Side::Sell, lob::OrderType::Limit, 3);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 2u);
    EXPECT_EQ(trades[1].qty, 2u);
}

TEST_F(OptimizedOrderBookTest, ModifyIncreaseQtyLosesFifo) {
    add(1, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 2);

    EXPECT_TRUE(book.modify_order(1, 100, 20, trades));
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 30u);

    add(3, 100, 15, lob::Side::Sell, lob::OrderType::Limit, 3);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 2u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 1u);
    EXPECT_EQ(trades[1].qty, 5u);
}

TEST_F(OptimizedOrderBookTest, ModifyPriceChangeLosesFifoAndCanCross) {
    add(1, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 105, 10, lob::Side::Sell, lob::OrderType::Limit, 2);

    EXPECT_TRUE(book.modify_order(1, 106, 10, trades));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_order_id, 2u);
    EXPECT_EQ(trades[0].taker_order_id, 1u);
    EXPECT_EQ(trades[0].price, 105u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(OptimizedOrderBookTest, ModifyToZeroQtyCancels) {
    add(1, 100, 10, lob::Side::Buy);
    EXPECT_TRUE(book.modify_order(1, 100, 0, trades));
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 0u);
    EXPECT_FALSE(book.modify_order(1, 100, 5, trades));
}

TEST_F(OptimizedOrderBookTest, DuplicateOrderIdAndZeroQtyIgnored) {
    add(1, 100, 10, lob::Side::Buy);
    add(1, 105, 20, lob::Side::Sell);
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 10u);
    EXPECT_FALSE(book.best_ask().has_value());

    add(2, 100, 0, lob::Side::Buy);
    EXPECT_FALSE(book.cancel_order(2));
}

TEST_F(OptimizedOrderBookTest, SparseLargeOrderIdsSupported) {
    constexpr lob::OrderId kZeroId = 0;
    constexpr lob::OrderId kHugeId = std::numeric_limits<lob::OrderId>::max() - 1;

    add(kZeroId, 100, 15, lob::Side::Buy);
    add(kHugeId, 101, 20, lob::Side::Sell);

    EXPECT_EQ(book.best_bid(), 100u);
    EXPECT_EQ(book.best_ask(), 101u);
    EXPECT_TRUE(book.cancel_order(kZeroId));
    EXPECT_TRUE(book.cancel_order(kHugeId));
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(OptimizedOrderBookTest, PoolRecyclesNodesAcrossManyCycles) {
    // Small pool of 1024; churn 10,000 add/cancel cycles to verify O(1) free-list recycling.
    for (lob::OrderId id = 1; id <= 10'000; ++id) {
        add(id, static_cast<lob::Price>(100 + (id % 20)), 5,
            (id % 2 == 0) ? lob::Side::Buy : lob::Side::Sell);
        if (id > 50) {
            book.cancel_order(id - 50);
        }
    }
    EXPECT_TRUE(book.best_bid().has_value() || book.best_ask().has_value());
}
