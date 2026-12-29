#include <gtest/gtest.h>

#include <cstdint>
#include <thread>
#include <vector>

#include "lob/matching_engine.hpp"
#include "lob/optimized_order_book.hpp"
#include "lob/spsc_queue.hpp"

TEST(SpscQueueTest, SingleThreadedFifoAndBoundaries) {
    lob::SpscQueue<int, 8> q;
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size_approx(), 0u);
    EXPECT_EQ(q.capacity(), 8u);

    int out = -1;
    EXPECT_FALSE(q.try_pop(out));

    // Fill to full capacity (all 8 slots usable)
    for (int i = 0; i < 8; ++i) {
        EXPECT_TRUE(q.try_push(i));
    }
    EXPECT_EQ(q.size_approx(), 8u);
    EXPECT_FALSE(q.empty());
    EXPECT_FALSE(q.try_push(999));

    // Pop all in strict FIFO order
    for (int i = 0; i < 8; ++i) {
        ASSERT_TRUE(q.try_pop(out));
        EXPECT_EQ(out, i);
    }
    EXPECT_TRUE(q.empty());
    EXPECT_FALSE(q.try_pop(out));
}

TEST(SpscQueueTest, WrapAroundCorrectness) {
    lob::SpscQueue<std::uint64_t, 16> q;
    std::uint64_t next_push = 0;
    std::uint64_t next_pop  = 0;
    std::uint64_t out       = 0;

    // Cycle 10x capacity in partial bursts to exercise wrap-around thoroughly.
    for (int round = 0; round < 32; ++round) {
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(q.try_push(next_push++));
        }
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(q.try_pop(out));
            EXPECT_EQ(out, next_pop++);
        }
    }
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(next_push, next_pop);
}

TEST(SpscQueueTest, MultiThreadedOneMillionInts) {
    constexpr std::uint64_t kCount = 1'000'000;
    lob::SpscQueue<std::uint64_t, 4096> q;

    std::thread producer([&]() {
        for (std::uint64_t i = 0; i < kCount; ++i) {
            while (!q.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    std::uint64_t expected = 0;
    std::uint64_t val      = 0;
    while (expected < kCount) {
        if (q.try_pop(val)) {
            ASSERT_EQ(val, expected) << "Mismatch at index " << expected;
            ++expected;
        }
    }

    producer.join();
    EXPECT_TRUE(q.empty());
}

TEST(MatchingEngineTest, EndToEndPipelineMatchesDirectExecution) {
    constexpr lob::Price kMinPrice = 90;
    constexpr lob::Price kMaxPrice = 120;

    std::vector<lob::OrderEvent> events;
    events.push_back(lob::OrderEvent::make_add({1, 100, 50, 1, lob::Side::Buy, lob::OrderType::Limit}));
    events.push_back(lob::OrderEvent::make_add({2, 100, 30, 2, lob::Side::Buy, lob::OrderType::Limit}));
    events.push_back(lob::OrderEvent::make_add({3, 101, 40, 3, lob::Side::Sell, lob::OrderType::Limit}));
    events.push_back(lob::OrderEvent::make_add({4, 102, 20, 4, lob::Side::Sell, lob::OrderType::Limit}));
    events.push_back(lob::OrderEvent::make_modify(1, 100, 25));     // In-place qty decrease
    events.push_back(lob::OrderEvent::make_modify(2, 101, 35));     // Price change -> crosses ask 3
    events.push_back(lob::OrderEvent::make_cancel(4));              // Cancel ask 4
    events.push_back(lob::OrderEvent::make_add({5, 99, 60, 5, lob::Side::Sell, lob::OrderType::Limit}));
    events.push_back(lob::OrderEvent::make_add({6, 0, 15, 6, lob::Side::Buy, lob::OrderType::Market}));
    events.push_back(lob::OrderEvent::make_add({7, 98, 10, 7, lob::Side::Buy, lob::OrderType::Limit}));

    // Reference: execute directly on an OptimizedOrderBook
    lob::OptimizedOrderBook direct_book{kMinPrice, kMaxPrice, 1024};
    std::vector<lob::Trade> trades;
    std::size_t expected_trades = 0;
    for (const auto& ev : events) {
        trades.clear();
        switch (ev.type) {
            case lob::EventType::Add:
                direct_book.add_order(ev.req, trades);
                break;
            case lob::EventType::Cancel:
                (void)direct_book.cancel_order(ev.req.id);
                break;
            case lob::EventType::Modify:
                (void)direct_book.modify_order(ev.req.id, ev.req.price, ev.req.qty, trades);
                break;
            case lob::EventType::Shutdown:
                break;
        }
        expected_trades += trades.size();
    }

    // Pipeline: feed through SPSC queue into MatchingEngine
    lob::OptimizedOrderBook engine_book{kMinPrice, kMaxPrice, 1024};
    lob::MatchingEngine<1024> engine{engine_book, /*producer_core=*/0, /*consumer_core=*/1};
    const lob::EngineStats stats = engine.run_producer(events);

    EXPECT_EQ(stats.events_processed, events.size());
    EXPECT_EQ(stats.trades_executed, expected_trades);
    EXPECT_EQ(engine_book.best_bid(), direct_book.best_bid());
    EXPECT_EQ(engine_book.best_ask(), direct_book.best_ask());

    for (lob::Price p = kMinPrice; p <= kMaxPrice; ++p) {
        EXPECT_EQ(engine_book.volume_at_price(lob::Side::Buy, p),
                  direct_book.volume_at_price(lob::Side::Buy, p))
            << "Buy volume mismatch at price " << p;
        EXPECT_EQ(engine_book.volume_at_price(lob::Side::Sell, p),
                  direct_book.volume_at_price(lob::Side::Sell, p))
            << "Sell volume mismatch at price " << p;
    }
}
