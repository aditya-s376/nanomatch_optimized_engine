# NanoMatch

**A C++20 limit order book that puts an STL reference engine beside a cache-conscious implementation—and measures both against the same workload and correctness checks.**

NanoMatch is a small, auditable matching engine and replay benchmark. It models price-time priority, compares a straightforward `std::map`-based book with a purpose-built book, and can replay a CSV stream either directly or through a three-thread pipeline.

> **At a glance:** On the recorded WSL2 / Intel Core i5-13420H run, the optimized engine processed the 10M-event replay at **15.95M events/s vs. 8.59M** for the baseline (1.86×). The result is workload- and machine-specific; the trade-offs and full measurements are below.

## How it fits together

The same event stream and matching rules are used by both engines. In pipeline mode, reading/parsing, matching, and checksum calculation run in separate stages connected by single-producer/single-consumer queues.

```text
Single-thread replay
  CSV ── mmap + parse ──► events ──► BaselineOrderBook or FastOrderBook ──► checksum

Three-thread pipeline
  CSV ──► [reader + parser] ── SPSC<OrderEvent> ──► [book engine]
                                                       │
  checksum ◄── [trade consumer] ◄── SPSC<Trade> ◄──────┘

FastOrderBook
  price-indexed lookup                         price-indexed lookup
  bid_levels[tick] ──► PriceLevel*             PriceLevel* ◄── ask_levels[tick]
                           │                        │
  Bid active list          ▼                        ▼          Ask active list
  best ──► [99.99] ◄──► [99.98] ...       best ──► [100.01] ◄──► [100.02] ...

  Each active PriceLevel owns a fixed-capacity ArenaArray<Order>:
       [32-byte Order][32-byte Order][32-byte Order] ...
        contiguous storage; FIFO head advances
```

The active-level lists skip empty price ticks when matching. Bid levels link from best to worse (lower) prices; ask levels link from best to worse (higher) prices. The flat arrays and lists serve different jobs: direct lookup by price, and traversal over populated levels.

## The engine, intuitively

Prices are integer ticks (one tick is `0.01`), not floating-point values. An incoming order first matches crossing resting orders at the best available price, preserving FIFO within each price level. Trades execute at the resting order's price. A limit order may rest with its unfilled quantity; a market order is immediate-or-cancel, matches within its protective price cap, and discards any remainder.

The baseline is deliberately simple: a `std::map` of prices to FIFO order queues. It is the readable reference point, not a straw-man implementation. See [BaselineOrderBook](./src/core/baseline_order_book.h) and [FastOrderBook](./src/core/fast_order_book.h). The fast engine instead uses a bounded price grid and contiguous order storage:

| Structure | Job | Benefit | Cost |
|---|---|---|---|
| Flat price-to-level pointer arrays | Find a level by exact price | Direct, O(1) price lookup | Reserves space for the configured price range |
| Intrusive list of active levels | Walk from the best price during matching | Skips empty prices | Linking a *new* level scans toward a neighboring active level |
| Arena-backed `ArenaArray<Order>` | Store a level's orders contiguously | Stable pointers, no vector growth or per-order storage allocation | Fixed capacity; the arena reserves memory up front |
| Tombstones plus a sliding head | Cancel/fill without moving later FIFO orders | O(1) deletion and stable order addresses | Inactive entries remain until they reach the head or the level empties |
| `unordered_map<OrderId, Order*>` | Find a resting order to cancel | Avoids scanning the book | Still allocates hash-table nodes; this is **not** an allocation-free hot path |

Compared with a tree, the fast book avoids a pointer chase through tree nodes for each price lookup and keeps orders at a level close together in memory. It does **not** make every operation O(1): matching costs depend on fills, and linking a previously unseen price scans the price grid to find an active neighbor.

## Measured results

These are recorded Release measurements from **2026-12-03**, on **Windows/WSL2 with an Intel Core i5-13420H**. CPU frequency was not pinned, and the host power state was not recorded. Treat these as reproducible evidence for this setup—not as portable guarantees.

### Replay throughput

Median events/s across five runs (S-019); each replay was checksum-checked.

| Dataset | Baseline | Fast | Fast / baseline |
|---|---:|---:|---:|
| 1M events | 7.90M | 14.44M | 1.828× |
| 10M events | 8.59M | 15.95M | 1.857× |

### Per-operation microbenchmarks

CPU time in ns/op, median of ten repetitions (S-019).

| Workload | Baseline | Fast | Fast / baseline |
|---|---:|---:|---:|
| Resting add | 57.75 | 41.71 | 1.384× |
| Resting cancel | 206.00 | 57.84 | 3.561× |
| Match sweep | 42.47 | 48.75 | 0.871× |
| Fixture replay | 114.92 | 62.97 | 1.825× |

The match-sweep result is a useful counterexample: the fast engine was slower in that microbenchmark. Different data structures favor different workloads.

### Replay latency

Separate per-event latency runs (S-019), in nanoseconds. Timer overhead is included: 33.70 ns for the 1M run and 10.72 ns for the 10M run.

| Dataset | Engine | p50 | p99 |
|---|---|---:|---:|
| 1M events | Baseline | 209.87 | 1,017.20 |
| 1M events | Fast | 37.53 | 316.34 |
| 10M events | Baseline | 104.17 | 595.91 |
| 10M events | Fast | 44.43 | 398.29 |

These latency figures come from a separate timed-per-event pass; they are not the throughput-run timings.

### SPSC queue and pipeline

| Measurement | Result | Conditions |
|---|---:|---|
| Two-thread SPSC transfer | 12.9576M events/s | Release; median of five; 64K ring; WSL2 |
| Same-thread ring push/pop | 125.462M events/s | Release; median of five; 64K ring; WSL2 |
| Fast single-mode 10M CLI replay | 22.12M events/s | Replay interval; CSV load/parse reported separately |
| Fast pipeline-mode 10M CLI replay | 6.47M events/s | First event push through final trade sentinel; initial mmap excluded |

Both ring benchmarks process 1M `OrderEvent`s per iteration in real-time mode with a 0.2s minimum run time. The measured throughput coefficient of variation was 5.12% for the threaded transfer and 16.27% for same-thread push/pop.

The pipeline demonstrates concurrent ingestion, matching, and trade consumption; it is not automatically faster than replaying an already-loaded vector. Its timing window also differs from single mode, so these two CLI figures are not a direct apples-to-apples speedup comparison.

**Profiling status:** No cache-miss rates or call-graph images are included in this draft. Hardware counters were unavailable on the recorded WSL2 host, and no cachegrind/callgrind result is recorded. NanoMatch therefore makes no measured cache-miss-reduction claim.

## Design choices and trade-offs

- **D-1 — Bump arena:** aligned, contiguous allocations make storage predictable and keep related objects near each other. In return, individual objects cannot be freed, and memory is reserved up front.
- **D-2 — Fixed-capacity arrays:** each price level gets stable, contiguous order storage without vector growth. Capacity is a hard limit; a full level is rejected rather than resized in the hot path.
- **D-3 — Tombstone cancellation:** mark an order inactive instead of shifting the FIFO queue. Cancellation is constant-time, but traversal must skip inactive entries.
- **D-4 — Sliding read head:** advance past leading tombstones so already-consumed slots are not repeatedly scanned. Tombstones deeper in a level remain until the head reaches them or the level empties.
- **D-5 — Cached level counts and quantity:** maintain live-order count and total quantity as orders change, making empty checks and depth queries cheap. Every add, fill, and cancel must keep those counters consistent.
- **D-6 — Flat price index plus active-level list:** exact-price lookup is direct while matching walks only active prices. The list avoids scanning empty levels during matches; inserting a new price still scans to find its neighbor.
- **D-7 — Pointer-based order index:** map order IDs to their in-place order addresses for quick cancellation. This keeps addresses stable, but `unordered_map` still allocates nodes and prevents a strict “zero-allocation hot path” claim.

## Correctness before speed

- **Independent oracle:** the Python generator emits both event data and expected trade results/checksum.
- **Differential testing:** randomized operations compare the baseline and fast engines across many seeds.
- **Shared conformance tests:** both books implement the same C++20 concept and run against the same behavioral suite.
- **Pipeline and I/O checks:** parser edge cases, oracle replay, pipeline checksums, and reader-error shutdown are tested.
- **Sanitizers:** Debug uses AddressSanitizer and UndefinedBehaviorSanitizer; the threaded suite also runs under ThreadSanitizer.

The final Debug, Release, and TSan suites each passed **87/87 tests**. The 10k fixture checksum is `0x4d44027129025789`; the seed-1 10M dataset checksum is `0x5424ac7363cb1a31`.

## Build, run, and benchmark

### Build and test

```bash
cmake --preset debug
cmake --build --preset debug -j
ctest --preset debug

cmake --preset tsan
cmake --build --preset tsan -j
ctest --preset tsan

cmake --preset release
cmake --build --preset release -j
```

### Replay the committed fixture

```bash
./build/release/src/nanomatch \
  --input tests/data/orders_10k.csv --engine fast --mode single

./build/release/src/nanomatch \
  --input tests/data/orders_10k.csv --engine baseline --mode pipeline
```

Select `--engine fast|baseline` and `--mode single|pipeline`. The CLI checks a neighboring `.expected.json` file when one exists.

### Generate data and measure

```bash
python3 scripts/gen_orders.py \
  --events 1000000 --seed 42 --out data/orders_1m.csv
python3 scripts/gen_orders.py \
  --events 10000000 --seed 1 --out data/orders_10m.csv

./build/release/benchmarks/bench_order_book \
  --benchmark_repetitions=10 --benchmark_report_aggregates_only=true

./build/release/benchmarks/bench_throughput \
  --input data/orders_1m.csv --engine both --runs 5 --latency

./build/release/benchmarks/bench_ring_buffer \
  --benchmark_repetitions=5 --benchmark_min_time=0.2s
```

Benchmarks belong in Release builds. Keep the generated dataset, build type, repetition count, and machine conditions with any numbers you publish.

## Limitations and next refinements

- **The order index still allocates.** Replace `unordered_map<OrderId, Order*>` with a bounded, pre-sized ID-indexed array where the input's ID range permits it.
- **New-level linking scans.** A bitmap of active prices could find the neighboring level without a linear scan.
- **No compaction.** A level that remains non-empty can eventually exhaust its fixed-capacity array; compacting safely requires updating indexed order pointers.
- **Pipeline tuning is open.** Explore cached ring indices, batched transfers, and CPU affinity on a suitable native Linux host.
- **The input format is intentionally small.** A binary market-data parser, order modification, self-trade prevention, and multi-symbol books are future extensions.
- **Performance evidence is host-specific.** Native-Linux hardware-counter profiling and call graphs are still needed before making cache or broader latency claims.

NanoMatch is a focused engineering exercise: make the data-structure choices visible, preserve a trustworthy reference implementation, and let measured results—not slogans—show where the optimization helps.
