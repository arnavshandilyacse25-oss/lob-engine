# Ultra-Low-Latency Limit Order Book & Matching Engine (C++20)

A high-performance, deterministic Limit Order Book (LOB) and market matching engine written in strict C++20 (`-Wall -Wextra -Wpedantic`), evolving from a clean `std::map` baseline to a zero-hot-path-allocation engine decoupled over a cache-line-aligned lock-free SPSC ring buffer with a zero-copy Nasdaq ITCH 5.0-style binary parser.

> *Verified with 49/49 passing unit, SPSC stress, ITCH parser, and 150k-op differential fuzz tests (zero warnings under `-Wall -Wextra -Wpedantic`).*

## Architecture Overview

```text
  [Binary ITCH Feed]
          │  parse_next(std::span<const std::byte>)  (zero-copy, big-endian)
          ▼
  ┌───────────────────┐
  │  Producer Thread  │  (optional pthread_setaffinity_np core pinning)
  └─────────┬─────────┘
            │  OrderEvent (Add / Cancel / Modify / Shutdown)
            ▼
  ┌────────────────────────────────────────────────────────────────┐
  │  SpscQueue<OrderEvent, 65536>                                  │
  │   alignas(64) head_ + cached_tail_   (producer cache line)     │
  │   alignas(64) tail_ + cached_head_   (consumer cache line)     │
  │   memory_order_acquire / release only (no seq_cst)             │
  └─────────┬──────────────────────────────────────────────────────┘
            │
            ▼
  ┌────────────────────────────────────────────────────────────────┐
  │  Consumer Thread (MatchingEngine)                              │
  │   OptimizedOrderBook : IOrderBook                              │
  │    • Pre-allocated slab pool (O(1) intrusive free-list)        │
  │    • Intrusive doubly-linked lists (32-bit pool indices)       │
  │    • Flat tick arrays + 64-tick/word active-level bitmaps      │
  │    • Open-addressing hash map (backward-shift deletion)        │
  └────────────────────────────────────────────────────────────────┘
```

## Key Engineering Decisions

- **Zero Hot-Path Heap Allocations (`OptimizedOrderBook`):** Pre-allocates the `OrderNode` slab pool, flat tick-indexed `PriceLevel` arrays, active-level bitmaps, and order lookup table up front; the `trades` buffer is pre-reserved inside the consumer thread.
- **Word-Level Active-Level Bitmaps:** Tracks non-empty bid and ask ticks in compact `uint64_t` bitmaps (64 ticks per word) and advances `best_bid_idx_` / `best_ask_idx_` using `std::countl_zero` / `std::countr_zero`, eliminating linear empty-tick scans during sweeps and cancels.
- **Compact 32-Bit Intrusive Indices:** Doubly-linked price-level lists and the free-list store 32-bit pool indices (`kNullIdx` sentinel) instead of 64-bit pointers for tighter cache density.
- **Tombstone-Free O(1) Lookup:** Power-of-2 open-addressing hash table (`<= 0.5` load factor) with splitmix64 mixing and **tombstone-free backward-shift deletion (linear probing)**—supports arbitrary 64-bit `OrderId`s (including `0` and `UINT64_MAX - 1`) without degradation over long add/cancel churn.
- **Cache-Line-Isolated Lock-Free SPSC Queue:** `head_`, `tail_`, and `buffer_` live on separate 64-byte cache lines (`alignas(64)`) to prevent false sharing. Uses `acquire`/`release` ordering plus cached peer indices (`cached_head_`/`cached_tail_`) to cut cross-core traffic, ensuring zero dropped or reordered messages across the bounded SPSC ring buffer (verified over 1M multi-threaded messages).
- **Zero-Copy ITCH 5.0-Style Parser:** Fixed-size big-endian codecs for `AddOrder` (`'A'`, 26B), `OrderCancel` (`'X'`, 9B), `OrderReplace` (`'U'`, 17B), and `MarketOrder` (`'M'`, 22B) parsed directly from `std::span<const std::byte>`.
- **Differential Fuzz Verification:** Every phase is guarded by Google Test, including a seeded **150,000-op** differential fuzz test asserting element-for-element equality of trades, return values, top-of-book prices, and full-range level volumes between `NaiveOrderBook` and `OptimizedOrderBook`.

## Benchmarks

Measured on **Windows (MinGW-W64 GCC 16.2.0, `-O3 -march=native -DNDEBUG`, 16-core x86_64 @ 3.69 GHz, 24 MiB L3)** with a deterministic **250,000-op** workload (45% limit add, 40% cancel, 10% modify, 5% market; 108,087 trades matched).

### Google Benchmark (`lob_benchmarks --benchmark_min_time=0.2s`)

| Benchmark | Wall Time (ms) | Notes |
| --- | ---: | --- |
| `BM_NaiveOrderBook` | **17.3 ms** | `std::map` + `std::list` + `std::unordered_map` (14.4 M ops/s CPU) |
| `BM_OptimizedOrderBook` | **7.73 ms** | Slab + flat arrays + bitmaps (**2.24× faster wall time**, 32.0 M ops/s CPU) |
| `BM_MatchingEngine_SPSC` | **13.5 ms** | Producer → `SpscQueue<65536>` → Consumer (~18.5 M ops/s end-to-end wall) |
| `BM_MatchingEngine_SPSC_Pinned` | **13.6 ms** | Core pinning is a no-op on Windows; re-run on Linux/WSL2 for `pthread_setaffinity_np` |

### Per-Operation Latency (`lob_latency 250000 --rdtsc`, after 50k-op warmup)

| Implementation | Total (ms) | Throughput (ops/s) | Mean (ns) | p50 (ns) | p95 (ns) | p99 (ns) | p99.9 (ns) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Naive (`std::map` + `std::list`) | 34.0 | 7,361,060 | 108.5 | 100 | 200 | 300 | 400 |
| Optimized (Slab + Flat + Bitmap + Open-Addr) | **29.1** | **8,594,669** | **89.8** | 100 | 200 | 300 | 400 |

| Implementation | p50 (`rdtsc` cycles) | p99 (`rdtsc` cycles) | p99.9 (`rdtsc` cycles) |
| --- | ---: | ---: | ---: |
| Naive (`std::map` + `std::list`) | 186 (~50 ns) | 998 | 1450 |
| Optimized (Slab + Flat + Bitmap + Open-Addr) | **110 (~30 ns)** | 1014 | **1414** |

### Throughput & Latency Notes
- `BM_MatchingEngine_SPSC` end-to-end wall throughput (~18.5 M ops/s) is lower than single-threaded `BM_OptimizedOrderBook` (~32 M ops/s) because it includes cross-core atomic synchronization, cache-line transfer overhead, and unpinned OS thread scheduling on Windows.
- `lob_latency` runs a 50k-op warmup pass before timing. On Windows, `std::chrono::steady_clock` has 100 ns tick granularity, so `rdtsc` provides the clearer sub-100 ns comparison (**1.69× lower p50 latency**, and `p99.9` reduced from 3562 → 1414 cycles after adding active-level bitmaps and warmup). Note that Google Benchmark reports `items_per_second` using the calling thread's CPU time, so wall time is reported above for the multi-threaded SPSC runs.

### Linux / WSL2 Benchmarks (GCC 13.3.0, with Core Pinning)

Measured on **WSL2 Linux (GCC 13.3.0, Ninja, `build-linux/`)** with the same **250,000-op** workload:

#### Google Benchmark (`lob_benchmarks`)

| Benchmark | Wall Time (ms) | CPU Time (ms) | Throughput / Notes |
| --- | ---: | ---: | --- |
| `BM_NaiveOrderBook` | **25.7 ms** | 23.7 ms | 10.55M ops/s |
| `BM_OptimizedOrderBook` | **9.28 ms** | 8.56 ms | 29.21M ops/s (**2.77× faster wall time**) |
| `BM_MatchingEngine_SPSC` | **19.4 ms** | — | ~12.9M ops/s end-to-end wall |
| `BM_MatchingEngine_SPSC_Pinned` | **18.8 ms** | — | ~13.3M ops/s end-to-end wall |

#### Per-Operation Latency (`lob_latency 250000 --rdtsc`)

| Implementation | Total (ms) | Throughput (ops/s) | Mean (ns) | p50 (ns) | p95 (ns) | p99 (ns) | p99.9 (ns) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Naive | 47.5 | 5.26M | 151.2 | 118 | 336 | 513 | 913 |
| Optimized | **39.2** | **6.37M (1.21×)** | **125.5** | **73** | 348 | **504** | **641** |

| Implementation | p50 (`rdtsc` cycles) | p99 (`rdtsc` cycles) | p99.9 (`rdtsc` cycles) |
| --- | ---: | ---: | ---: |
| Naive | 250 | 1536 | 2822 |
| Optimized | **122** | 1546 | **2042** |

#### Measurement Notes
- Google Benchmark's default `items_per_second` on multi-threaded `SPSC` benchmarks divides by main-thread CPU wait time, so end-to-end throughput is reported from **wall time**.
- Hardware PMU counters (`perf stat` `cycles`, `cache-misses`, `branch-misses`) return `<not supported>` inside WSL2 virtualization and require bare-metal Linux.
- CPU frequency scaling can affect raw `rdtsc` cycle counts, so both `steady_clock` (ns) and `rdtsc` (cycles) are reported.

### Known Limitations / Production Extensions
- **Fixed Price-Band Arrays:** `OptimizedOrderBook` maps ticks directly onto a pre-allocated `[min_price, max_price]` array; out-of-range limit orders are ignored. A production deployment would add dynamic price-band rebasing or a fallback overflow map.
- **No State Recovery:** The ITCH parser handles incremental order events only; production feed handlers pair incremental replay with periodic snapshot messages and sequence-gap recovery.

## Build & Run

### Linux / WSL2
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Benchmarks & latency histogram
./build/lob_benchmarks
./build/lob_latency 250000 --rdtsc

# Hardware performance counters (optional build dir arg defaults to `build`, falls back to `build-linux`)
chmod +x scripts/run_perf.sh
./scripts/run_perf.sh 250000
./scripts/run_perf.sh 250000 build-linux
```

### Windows (MinGW-W64 + Ninja)
```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure

.\build\lob_benchmarks.exe
.\build\lob_latency.exe 250000 --rdtsc
```

*(If your MinGW CMake lacks a TLS CA bundle for `FetchContent`, download Google Test `v1.15.2` and Google Benchmark `v1.9.1` locally and pass `-DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=...` and `-DFETCHCONTENT_SOURCE_DIR_GOOGLEBENCHMARK=...`.)*

## Project Layout

```text
include/lob/
  types.hpp                 Core types (OrderId, Price, Qty, Timestamp, OrderRequest, Trade)
  order_book.hpp            Common IOrderBook interface
  naive_order_book.hpp      Baseline implementation (std::map + std::list + std::unordered_map)
  optimized_order_book.hpp  Hardware-optimized book (slab + flat + bitmaps)
  spsc_queue.hpp            Cache-line-aligned lock-free SPSC ring buffer
  thread_utils.hpp          Linux pthread_setaffinity_np core pinning helper
  matching_engine.hpp       Decoupled Producer -> SPSC -> Consumer engine runner
  itch_parser.hpp           Zero-copy Nasdaq ITCH 5.0-style binary parser
src/
  naive_order_book.cpp
  optimized_order_book.cpp
  main.cpp
tests/
  test_sanity.cpp
  test_naive_order_book.cpp
  test_optimized_order_book.cpp
  test_differential_fuzz.cpp
  test_spsc_queue.cpp
  test_itch_parser.cpp
benchmarks/
  workload.hpp
  bench_lob.cpp
  latency_report.cpp
scripts/
  run_perf.sh
```
