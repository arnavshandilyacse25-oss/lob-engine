#include <benchmark/benchmark.h>

#include <cstddef>
#include <memory>
#include <vector>

#include "lob/matching_engine.hpp"
#include "lob/naive_order_book.hpp"
#include "lob/optimized_order_book.hpp"
#include "workload.hpp"

namespace {

constexpr std::size_t kWorkloadOps = 250'000;

const std::vector<lob::OrderEvent>& shared_workload() {
    static const std::vector<lob::OrderEvent> kEvents =
        lob::bench::generate_workload(kWorkloadOps);
    return kEvents;
}

void BM_NaiveOrderBook(benchmark::State& state) {
    const auto& events = shared_workload();
    std::vector<lob::Trade> trades;
    trades.reserve(256);

    for (auto _ : state) {
        lob::NaiveOrderBook book;
        for (const auto& ev : events) {
            lob::bench::replay_event(book, ev, trades);
        }
        auto bid = book.best_bid();
        auto ask = book.best_ask();
        benchmark::DoNotOptimize(bid);
        benchmark::DoNotOptimize(ask);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(events.size()));
}

void BM_OptimizedOrderBook(benchmark::State& state) {
    const auto& events = shared_workload();
    std::vector<lob::Trade> trades;
    trades.reserve(256);

    for (auto _ : state) {
        state.PauseTiming();
        lob::OptimizedOrderBook book{lob::bench::kBenchMinPrice, lob::bench::kBenchMaxPrice,
                                     kWorkloadOps};
        state.ResumeTiming();

        for (const auto& ev : events) {
            lob::bench::replay_event(book, ev, trades);
        }
        auto bid = book.best_bid();
        auto ask = book.best_ask();
        benchmark::DoNotOptimize(bid);
        benchmark::DoNotOptimize(ask);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(events.size()));
}

void BM_MatchingEngine_SPSC(benchmark::State& state) {
    const auto& events = shared_workload();

    for (auto _ : state) {
        state.PauseTiming();
        lob::OptimizedOrderBook book{lob::bench::kBenchMinPrice, lob::bench::kBenchMaxPrice,
                                     kWorkloadOps};
        auto engine = std::make_unique<lob::MatchingEngine<65536>>(
            book, /*producer_core=*/-1, /*consumer_core=*/-1);
        state.ResumeTiming();

        const auto stats = engine->run_producer(events);
        auto trades_executed = stats.trades_executed;
        benchmark::DoNotOptimize(trades_executed);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(events.size()));
}

void BM_MatchingEngine_SPSC_Pinned(benchmark::State& state) {
    const auto& events = shared_workload();

    for (auto _ : state) {
        state.PauseTiming();
        lob::OptimizedOrderBook book{lob::bench::kBenchMinPrice, lob::bench::kBenchMaxPrice,
                                     kWorkloadOps};
        auto engine = std::make_unique<lob::MatchingEngine<65536>>(
            book, /*producer_core=*/0, /*consumer_core=*/1);
        state.ResumeTiming();

        const auto stats = engine->run_producer(events);
        auto trades_executed = stats.trades_executed;
        benchmark::DoNotOptimize(trades_executed);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(events.size()));
}

}  // namespace

BENCHMARK(BM_NaiveOrderBook)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_OptimizedOrderBook)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_MatchingEngine_SPSC)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_MatchingEngine_SPSC_Pinned)->Unit(benchmark::kMillisecond);
