#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#define LOB_HAS_RDTSC 1
#else
#define LOB_HAS_RDTSC 0
#endif

#include "lob/naive_order_book.hpp"
#include "lob/optimized_order_book.hpp"
#include "workload.hpp"

namespace {

struct LatencySummary {
    double throughput_ops_per_sec{};
    double total_ms{};
    double mean_ns{};
    std::uint64_t p50_ns{};
    std::uint64_t p95_ns{};
    std::uint64_t p99_ns{};
    std::uint64_t p999_ns{};
    std::uint64_t p50_cyc{};
    std::uint64_t p99_cyc{};
    std::uint64_t p999_cyc{};
    std::size_t trades{};
};

[[nodiscard]] std::uint64_t percentile(const std::vector<std::uint64_t>& sorted, double p) {
    if (sorted.empty()) {
        return 0;
    }
    const std::size_t idx =
        static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1));
    return sorted[idx];
}

template <typename Book>
LatencySummary measure_book(Book& book,
                            const std::vector<lob::OrderEvent>& events,
                            bool record_rdtsc) {
    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(events.size());

    std::vector<std::uint64_t> latencies_cyc;
    if (record_rdtsc) {
        latencies_cyc.reserve(events.size());
    }

    std::vector<lob::Trade> trades;
    trades.reserve(256);

    std::size_t total_trades = 0;

    const auto wall_start = std::chrono::steady_clock::now();
    for (const auto& ev : events) {
        const auto t0 = std::chrono::steady_clock::now();
#if LOB_HAS_RDTSC
        const std::uint64_t c0 = record_rdtsc ? __rdtsc() : 0;
#endif

        lob::bench::replay_event(book, ev, trades);

#if LOB_HAS_RDTSC
        const std::uint64_t c1 = record_rdtsc ? __rdtsc() : 0;
#endif
        const auto t1 = std::chrono::steady_clock::now();

        latencies_ns.push_back(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
#if LOB_HAS_RDTSC
        if (record_rdtsc) {
            latencies_cyc.push_back(c1 - c0);
        }
#endif
        total_trades += trades.size();
    }
    const auto wall_end = std::chrono::steady_clock::now();

    const double total_ns =
        std::chrono::duration<double, std::nano>(wall_end - wall_start).count();
    const double sum_ns =
        std::accumulate(latencies_ns.begin(), latencies_ns.end(), 0.0);

    std::sort(latencies_ns.begin(), latencies_ns.end());
    if (record_rdtsc) {
        std::sort(latencies_cyc.begin(), latencies_cyc.end());
    }

    LatencySummary s{};
    s.total_ms = total_ns / 1e6;
    s.throughput_ops_per_sec =
        static_cast<double>(events.size()) / (total_ns / 1e9);
    s.mean_ns = sum_ns / static_cast<double>(latencies_ns.size());
    s.p50_ns  = percentile(latencies_ns, 0.50);
    s.p95_ns  = percentile(latencies_ns, 0.95);
    s.p99_ns  = percentile(latencies_ns, 0.99);
    s.p999_ns = percentile(latencies_ns, 0.999);
    if (record_rdtsc) {
        s.p50_cyc  = percentile(latencies_cyc, 0.50);
        s.p99_cyc  = percentile(latencies_cyc, 0.99);
        s.p999_cyc = percentile(latencies_cyc, 0.999);
    }
    s.trades = total_trades;
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    std::size_t num_ops = 250'000;
    bool use_rdtsc = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--rdtsc") {
            use_rdtsc = true;
        } else {
            const long long parsed = std::atoll(argv[i]);
            if (parsed > 0) {
                num_ops = static_cast<std::size_t>(parsed);
            }
        }
    }

    const auto events = lob::bench::generate_workload(num_ops);
    const std::size_t warmup_ops = std::min<std::size_t>(num_ops, 50'000);
    const std::vector<lob::OrderEvent> warmup_events(
        events.begin(), events.begin() + static_cast<std::ptrdiff_t>(warmup_ops));

    // Warmup pass to prime instruction caches, branch predictors, and allocator pages.
    {
        lob::NaiveOrderBook w_naive;
        std::vector<lob::Trade> w_trades;
        w_trades.reserve(256);
        for (const auto& ev : warmup_events) {
            lob::bench::replay_event(w_naive, ev, w_trades);
        }
        lob::OptimizedOrderBook w_opt{lob::bench::kBenchMinPrice, lob::bench::kBenchMaxPrice, num_ops};
        for (const auto& ev : warmup_events) {
            lob::bench::replay_event(w_opt, ev, w_trades);
        }
    }

    lob::NaiveOrderBook naive;
    const LatencySummary naive_s = measure_book(naive, events, use_rdtsc);

    lob::OptimizedOrderBook opt{lob::bench::kBenchMinPrice, lob::bench::kBenchMaxPrice, num_ops};
    const LatencySummary opt_s = measure_book(opt, events, use_rdtsc);

    const double speedup = opt_s.throughput_ops_per_sec / naive_s.throughput_ops_per_sec;

    std::cout << "Workload: " << num_ops << " ops (45% limit add, 40% cancel, 10% modify, 5% market)\n";
    std::cout << "Trades matched: Naive=" << naive_s.trades << ", Optimized=" << opt_s.trades << "\n\n";

    std::cout << std::fixed << std::setprecision(1);
    std::cout << "| Implementation | Total (ms) | Throughput (ops/s) | Mean (ns) | p50 (ns) | p95 (ns) | p99 (ns) | p99.9 (ns) |\n";
    std::cout << "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    std::cout << "| Naive (`std::map` + `std::list`) | "
              << naive_s.total_ms << " | "
              << std::setprecision(0) << naive_s.throughput_ops_per_sec << " | "
              << std::setprecision(1) << naive_s.mean_ns << " | "
              << naive_s.p50_ns << " | "
              << naive_s.p95_ns << " | "
              << naive_s.p99_ns << " | "
              << naive_s.p999_ns << " |\n";
    std::cout << "| Optimized (Slab + Flat + Open-Addr) | "
              << opt_s.total_ms << " | "
              << std::setprecision(0) << opt_s.throughput_ops_per_sec << " | "
              << std::setprecision(1) << opt_s.mean_ns << " | "
              << opt_s.p50_ns << " | "
              << opt_s.p95_ns << " | "
              << opt_s.p99_ns << " | "
              << opt_s.p999_ns << " |\n\n";

    std::cout << std::setprecision(2)
              << "Speedup (Optimized vs Naive throughput): **" << speedup << "x**\n";

#if LOB_HAS_RDTSC
    if (use_rdtsc) {
        std::cout << "\nRDTSC Cycle Quantiles:\n"
                  << "| Implementation | p50 (cycles) | p99 (cycles) | p99.9 (cycles) |\n"
                  << "| --- | ---: | ---: | ---: |\n"
                  << "| Naive | " << naive_s.p50_cyc << " | " << naive_s.p99_cyc << " | " << naive_s.p999_cyc << " |\n"
                  << "| Optimized | " << opt_s.p50_cyc << " | " << opt_s.p99_cyc << " | " << opt_s.p999_cyc << " |\n";
    }
#endif

    return 0;
}
