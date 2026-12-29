#include <gtest/gtest.h>

#include <vector>

#include "lob/naive_order_book.hpp"

namespace {

class NaiveOrderBookTest : public ::testing::Test {
protected:
    lob::NaiveOrderBook book;
    std::vector<lob::Trade> trades;

    void add(lob::OrderId id, lob::Price price, lob::Qty qty, lob::Side side,
             lob::OrderType type = lob::OrderType::Limit, lob::Timestamp ts = 0) {
        book.add_order({id, price, qty, ts, side, type}, trades);
    }
};

}  // namespace

TEST_F(NaiveOrderBookTest, EmptyBookQueries) {
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 0u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 100), 0u);
}

TEST_F(NaiveOrderBookTest, SingleRestingOrders) {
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

TEST_F(NaiveOrderBookTest, ExactFill) {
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

TEST_F(NaiveOrderBookTest, PartialFillAggressiveSmaller) {
    add(1, 100, 50, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 102, 20, lob::Side::Buy, lob::OrderType::Limit, 2);

    ASSERT_EQ(trades.size(), 1u);
    // Trade must execute at resting (maker) price 100, not taker's limit 102.
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 20u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].taker_order_id, 2u);

    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.best_ask(), 100u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 100), 30u);
}

TEST_F(NaiveOrderBookTest, PartialFillRestingSmaller) {
    add(1, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 98, 50, lob::Side::Sell, lob::OrderType::Limit, 2);

    ASSERT_EQ(trades.size(), 1u);
    // Trade executes at resting bid price 100, remainder rests at sell limit 98.
    EXPECT_EQ(trades[0].price, 100u);
    EXPECT_EQ(trades[0].qty, 20u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].taker_order_id, 2u);
    EXPECT_EQ(trades[0].taker_side, lob::Side::Sell);

    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.best_ask(), 98u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Sell, 98), 30u);
}

TEST_F(NaiveOrderBookTest, MultiLevelLimitSweep) {
    add(1, 100, 10, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 101, 20, lob::Side::Sell, lob::OrderType::Limit, 2);
    add(3, 102, 30, lob::Side::Sell, lob::OrderType::Limit, 3);

    // Buy limit at 101 sweeps 100 and 101, leaving remainder resting at 101.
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

TEST_F(NaiveOrderBookTest, MarketOrderSweepAndDiscardRemainder) {
    add(1, 100, 10, lob::Side::Sell, lob::OrderType::Limit, 1);
    add(2, 102, 15, lob::Side::Sell, lob::OrderType::Limit, 2);

    // Market buy for 50 fills 25 across two levels; remaining 25 is discarded.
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

TEST_F(NaiveOrderBookTest, MarketOrderOnEmptyBookDoesNotRest) {
    add(1, 0, 100, lob::Side::Sell, lob::OrderType::Market, 1);
    EXPECT_TRUE(trades.empty());
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(NaiveOrderBookTest, FifoPriceTimePriority) {
    add(1, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 100, 15, lob::Side::Buy, lob::OrderType::Limit, 2);
    add(3, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 3);

    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 45u);

    // Sell 18 fills order 1 completely (10) and order 2 partially (8).
    add(4, 100, 18, lob::Side::Sell, lob::OrderType::Limit, 4);

    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 2u);
    EXPECT_EQ(trades[1].qty, 8u);

    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 27u);
}

TEST_F(NaiveOrderBookTest, CancelHeadMiddleTailAndEmptyLevel) {
    add(1, 100, 10, lob::Side::Buy);
    add(2, 100, 20, lob::Side::Buy);
    add(3, 100, 30, lob::Side::Buy);
    add(4, 99, 40, lob::Side::Buy);

    // Cancel middle
    EXPECT_TRUE(book.cancel_order(2));
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 40u);
    EXPECT_EQ(book.best_bid(), 100u);

    // Cancel head
    EXPECT_TRUE(book.cancel_order(1));
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 30u);
    EXPECT_EQ(book.best_bid(), 100u);

    // Cancel tail (empties level 100)
    EXPECT_TRUE(book.cancel_order(3));
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 0u);
    EXPECT_EQ(book.best_bid(), 99u);

    // Cancel last order
    EXPECT_TRUE(book.cancel_order(4));
    EXPECT_FALSE(book.best_bid().has_value());
}

TEST_F(NaiveOrderBookTest, CancelUnknownAndAlreadyFilled) {
    EXPECT_FALSE(book.cancel_order(999));

    add(1, 100, 10, lob::Side::Sell);
    add(2, 100, 10, lob::Side::Buy);

    EXPECT_FALSE(book.cancel_order(1));
    EXPECT_FALSE(book.cancel_order(2));
}

TEST_F(NaiveOrderBookTest, ModifyDecreaseQtyPreservesFifo) {
    add(1, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 100, 20, lob::Side::Buy, lob::OrderType::Limit, 2);

    EXPECT_TRUE(book.modify_order(1, 100, 10, trades));
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 30u);

    // Order 1 must still fill before Order 2.
    add(3, 100, 12, lob::Side::Sell, lob::OrderType::Limit, 3);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 1u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 2u);
    EXPECT_EQ(trades[1].qty, 2u);
}

TEST_F(NaiveOrderBookTest, ModifyIncreaseQtyLosesFifo) {
    add(1, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 2);

    EXPECT_TRUE(book.modify_order(1, 100, 20, trades));
    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 30u);

    // Order 1 moved behind Order 2, so Order 2 fills first.
    add(3, 100, 15, lob::Side::Sell, lob::OrderType::Limit, 3);
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].maker_order_id, 2u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_EQ(trades[1].maker_order_id, 1u);
    EXPECT_EQ(trades[1].qty, 5u);
}

TEST_F(NaiveOrderBookTest, ModifyPriceChangeLosesFifoAndCanCross) {
    add(1, 100, 10, lob::Side::Buy, lob::OrderType::Limit, 1);
    add(2, 105, 10, lob::Side::Sell, lob::OrderType::Limit, 2);

    // Move bid up to cross ask at 105.
    EXPECT_TRUE(book.modify_order(1, 106, 10, trades));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].maker_order_id, 2u);
    EXPECT_EQ(trades[0].taker_order_id, 1u);
    EXPECT_EQ(trades[0].price, 105u);
    EXPECT_EQ(trades[0].qty, 10u);
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(NaiveOrderBookTest, ModifyToZeroQtyCancels) {
    add(1, 100, 10, lob::Side::Buy);
    EXPECT_TRUE(book.modify_order(1, 100, 0, trades));
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 0u);
    EXPECT_FALSE(book.modify_order(1, 100, 5, trades));
}

TEST_F(NaiveOrderBookTest, ModifyUnknownOrderReturnsFalse) {
    EXPECT_FALSE(book.modify_order(42, 100, 10, trades));
    EXPECT_TRUE(trades.empty());
}

TEST_F(NaiveOrderBookTest, DuplicateOrderIdIgnored) {
    add(1, 100, 10, lob::Side::Buy);
    add(1, 105, 20, lob::Side::Sell);

    EXPECT_TRUE(trades.empty());
    EXPECT_EQ(book.best_bid(), 100u);
    EXPECT_EQ(book.volume_at_price(lob::Side::Buy, 100), 10u);
    EXPECT_FALSE(book.best_ask().has_value());
}

TEST_F(NaiveOrderBookTest, ZeroQtyAddIgnored) {
    add(1, 100, 0, lob::Side::Buy);
    EXPECT_FALSE(book.best_bid().has_value());
    EXPECT_FALSE(book.cancel_order(1));
}
