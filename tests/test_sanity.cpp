#include <gtest/gtest.h>

#include <memory>
#include <type_traits>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/types.hpp"

namespace {

class StubOrderBook final : public lob::IOrderBook {
public:
    void add_order(const lob::OrderRequest& /*req*/, std::vector<lob::Trade>& /*trades*/) override {}
    bool cancel_order(lob::OrderId /*id*/) override { return false; }
    bool modify_order(lob::OrderId /*id*/, lob::Price /*new_price*/, lob::Qty /*new_qty*/,
                      std::vector<lob::Trade>& /*trades*/) override {
        return false;
    }
    [[nodiscard]] std::optional<lob::Price> best_bid() const noexcept override { return std::nullopt; }
    [[nodiscard]] std::optional<lob::Price> best_ask() const noexcept override { return std::nullopt; }
    [[nodiscard]] lob::Qty volume_at_price(lob::Side /*side*/, lob::Price /*price*/) const noexcept override {
        return 0;
    }
};

}  // namespace

TEST(SanityTypesTest, TriviallyCopyableAndCompact) {
    EXPECT_TRUE(std::is_trivially_copyable_v<lob::OrderRequest>);
    EXPECT_TRUE(std::is_trivially_copyable_v<lob::Trade>);
    EXPECT_EQ(sizeof(lob::OrderId), 8u);
    EXPECT_EQ(sizeof(lob::Price), 4u);
    EXPECT_EQ(sizeof(lob::Qty), 4u);
    EXPECT_EQ(sizeof(lob::Timestamp), 8u);
}

TEST(SanityTypesTest, OppositeSide) {
    EXPECT_EQ(lob::opposite_side(lob::Side::Buy), lob::Side::Sell);
    EXPECT_EQ(lob::opposite_side(lob::Side::Sell), lob::Side::Buy);
}

TEST(SanityTypesTest, ValueEquality) {
    const lob::OrderRequest a{1, 10050, 25, 1000, lob::Side::Buy, lob::OrderType::Limit};
    const lob::OrderRequest b{1, 10050, 25, 1000, lob::Side::Buy, lob::OrderType::Limit};
    const lob::OrderRequest c{2, 10050, 25, 1000, lob::Side::Sell, lob::OrderType::Limit};
    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
}

TEST(SanityInterfaceTest, StubImplementsInterface) {
    std::unique_ptr<lob::IOrderBook> book = std::make_unique<StubOrderBook>();
    std::vector<lob::Trade> trades;

    book->add_order({1, 100, 10, 1, lob::Side::Buy, lob::OrderType::Limit}, trades);
    EXPECT_TRUE(trades.empty());
    EXPECT_FALSE(book->cancel_order(1));
    EXPECT_FALSE(book->modify_order(1, 101, 5, trades));
    EXPECT_FALSE(book->best_bid().has_value());
    EXPECT_FALSE(book->best_ask().has_value());
    EXPECT_EQ(book->volume_at_price(lob::Side::Buy, 100), 0u);
}
