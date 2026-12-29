#include <gtest/gtest.h>

#include <chrono>
#include <iostream>
#include <random>
#include <vector>

#include "lob/naive_order_book.hpp"
#include "lob/optimized_order_book.hpp"

TEST(DifferentialFuzzTest, NaiveMatchesOptimizedOver150kOps) {
    constexpr lob::Price kMinPrice = 900;
    constexpr lob::Price kMaxPrice = 1100;
    constexpr std::size_t kNumOps  = 150'000;

    lob::NaiveOrderBook naive;
    lob::OptimizedOrderBook opt{kMinPrice, kMaxPrice, 200'000};

    std::mt19937_64 rng(0xC0FFEE123456789BULL);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<lob::Price> price_dist(kMinPrice, kMaxPrice);
    std::uniform_int_distribution<lob::Qty> qty_dist(1, 100);
    std::uniform_int_distribution<int> side_dist(0, 1);

    std::vector<lob::OrderId> seen_ids;
    seen_ids.reserve(kNumOps);

    std::vector<lob::Trade> naive_trades;
    std::vector<lob::Trade> opt_trades;
    naive_trades.reserve(64);
    opt_trades.reserve(64);

    lob::OrderId next_id = 1;
    std::size_t total_trades = 0;

    auto verify_volumes = [&]() {
        for (lob::Price p = kMinPrice; p <= kMaxPrice; ++p) {
            ASSERT_EQ(naive.volume_at_price(lob::Side::Buy, p),
                      opt.volume_at_price(lob::Side::Buy, p))
                << "Buy volume mismatch at price " << p;
            ASSERT_EQ(naive.volume_at_price(lob::Side::Sell, p),
                      opt.volume_at_price(lob::Side::Sell, p))
                << "Sell volume mismatch at price " << p;
        }
    };

    const auto start = std::chrono::steady_clock::now();

    for (std::size_t step = 0; step < kNumOps; ++step) {
        naive_trades.clear();
        opt_trades.clear();

        const int op = op_dist(rng);

        if (op < 45) {
            // Limit order add
            const lob::OrderRequest req{
                .id        = next_id++,
                .price     = price_dist(rng),
                .qty       = qty_dist(rng),
                .timestamp = step,
                .side      = side_dist(rng) == 0 ? lob::Side::Buy : lob::Side::Sell,
                .type      = lob::OrderType::Limit,
            };
            seen_ids.push_back(req.id);
            naive.add_order(req, naive_trades);
            opt.add_order(req, opt_trades);
        } else if (op < 55) {
            // Market order add
            const lob::OrderRequest req{
                .id        = next_id++,
                .price     = 0,
                .qty       = qty_dist(rng),
                .timestamp = step,
                .side      = side_dist(rng) == 0 ? lob::Side::Buy : lob::Side::Sell,
                .type      = lob::OrderType::Market,
            };
            seen_ids.push_back(req.id);
            naive.add_order(req, naive_trades);
            opt.add_order(req, opt_trades);
        } else if (op < 75 && !seen_ids.empty()) {
            // Cancel previously seen ID (hits both active and already-filled/canceled)
            std::uniform_int_distribution<std::size_t> id_dist(0, seen_ids.size() - 1);
            const lob::OrderId id = seen_ids[id_dist(rng)];
            const bool r1 = naive.cancel_order(id);
            const bool r2 = opt.cancel_order(id);
            ASSERT_EQ(r1, r2) << "Cancel return mismatch at step " << step << " for id " << id;
        } else if (op < 90 && !seen_ids.empty()) {
            // Modify previously seen ID (covers qty decrease, increase, price change, qty=0)
            std::uniform_int_distribution<std::size_t> id_dist(0, seen_ids.size() - 1);
            const lob::OrderId id = seen_ids[id_dist(rng)];
            const lob::Price new_price = price_dist(rng);
            const lob::Qty new_qty = (op_dist(rng) < 10) ? 0u : qty_dist(rng);
            const bool r1 = naive.modify_order(id, new_price, new_qty, naive_trades);
            const bool r2 = opt.modify_order(id, new_price, new_qty, opt_trades);
            ASSERT_EQ(r1, r2) << "Modify return mismatch at step " << step << " for id " << id;
        } else if (op < 95 && !seen_ids.empty()) {
            // Duplicate ID add attempt
            std::uniform_int_distribution<std::size_t> id_dist(0, seen_ids.size() - 1);
            const lob::OrderRequest req{
                .id        = seen_ids[id_dist(rng)],
                .price     = price_dist(rng),
                .qty       = qty_dist(rng),
                .timestamp = step,
                .side      = side_dist(rng) == 0 ? lob::Side::Buy : lob::Side::Sell,
                .type      = lob::OrderType::Limit,
            };
            naive.add_order(req, naive_trades);
            opt.add_order(req, opt_trades);
        } else {
            // Unknown ID cancel/modify
            const lob::OrderId unknown_id = next_id + 1'000'000 + step;
            if (side_dist(rng) == 0) {
                ASSERT_EQ(naive.cancel_order(unknown_id), opt.cancel_order(unknown_id))
                    << "Unknown cancel mismatch at step " << step;
            } else {
                ASSERT_EQ(naive.modify_order(unknown_id, price_dist(rng), qty_dist(rng), naive_trades),
                          opt.modify_order(unknown_id, price_dist(rng), qty_dist(rng), opt_trades))
                    << "Unknown modify mismatch at step " << step;
            }
        }

        ASSERT_EQ(naive_trades, opt_trades) << "Trade vector mismatch at step " << step;
        ASSERT_EQ(naive.best_bid(), opt.best_bid()) << "best_bid mismatch at step " << step;
        ASSERT_EQ(naive.best_ask(), opt.best_ask()) << "best_ask mismatch at step " << step;

        total_trades += opt_trades.size();

        if (step % 1000 == 0) {
            verify_volumes();
        }
    }

    verify_volumes();

    const auto end = std::chrono::steady_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count();

    std::cout << "[DifferentialFuzz] Verified " << kNumOps << " ops, "
              << total_trades << " trades matched in " << ms << " ms.\n";
}
