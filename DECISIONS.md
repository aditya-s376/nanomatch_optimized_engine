# NanoMatch — Architectural Decisions & Optimizations Log

> Why the code is the way it is. D-1 … D-7 are the **original** decisions from the first build
> (kept faithful, with rebuild notes added). D-8 onwards were made during the rebuild planning.
> **Agents:** append new decisions at the bottom as `D-NN` using the template. Never silently change a decision.
> If you reverse one, add a new entry that says "supersedes D-x".

Template:
```markdown
## D-NN — Title  *(session S-NNN, date)*
**Problem:** …
**Decision:** …
**Trade-offs:** PRO … / CON …
**Affects:** files / sub-phases
```

---

## D-1 — Memory management: the arena allocator  *(original)*

**Problem:** `std::map`, `std::vector` and plain `new`/`malloc` go through the general-purpose heap allocator (which sometimes needs OS calls). This causes stalls, unpredictable latency, and data scattered across RAM, which hurts L1 cache hit rates.

**Decision:** an `ArenaAllocator` with a bump pointer. At startup, grab one large contiguous block (e.g. 256 MB) aligned to 64 bytes with `std::aligned_alloc(64, capacity)`. Each allocation rounds the offset up for alignment, returns the current pointer and bumps the offset.

**Trade-offs:** PRO: allocation is an O(1) add-and-mask; no allocator or OS calls while trading; objects allocated together sit together (prefetcher-friendly). CON: objects can't be freed individually (only a whole-arena `reset()`); memory is reserved up front.

**Rebuild notes:** the capacity must be rounded up to a multiple of 64 (an `aligned_alloc` requirement). Added an optional `prefault` (memset the whole block at startup) so the OS maps every page before trading starts. Otherwise the first touch of each 4 KB page triggers a page fault (a kernel entry) during trading, which would contradict "no syscalls on the hot path".

## D-2 — Dynamic collections: `ArenaArray`  *(original)*

**Problem:** `std::vector` reallocates and copies when it grows, which causes a latency spike.

**Decision:** a fixed-capacity array carved out of the arena when a `PriceLevel` is born (`LEVEL_CAPACITY = 4096` orders). Indexing is plain pointer arithmetic.

**Trade-offs:** PRO: never resizes; contiguous; pointers into it are stable for the level's lifetime (which is what makes D-7 possible). CON: a hard per-level limit.

**Rebuild notes:** the original **threw** when full. The rebuild returns `nullptr` from `push_back` and the engine reports `RejectReason::LevelFull` (exceptions on the hot path are slow and unpredictable). See D-13 for why levels rarely fill up.

## D-3 — Order deletion: logical deletion (tombstoning)  *(original)*

**Problem:** price-time priority is FIFO. `vector::erase` shifts every later order (O(N)); swap-and-pop breaks time priority.

**Decision:** `bool is_active` in `Order`. Cancel or full fill sets it to false; matching skips inactive orders.

**Trade-offs:** PRO: O(1) cancel; nothing moves; exact FIFO preserved. CON: a "graveyard" of dead slots that traversal has to skip.

## D-4 — Traversal penalty: the sliding read pointer  *(original)*

**Problem:** matching consumes from the front, so the front fills with tombstones and later matches would have to skip them all.

**Decision:** `ArenaArray` tracks `size_` (write) and `head_` (read). After matching, the head advances past every leading inactive slot, so `begin()` returns `data_ + head_`.

**Trade-offs:** PRO: front tombstones cost nothing after the first pass. CON: tombstones from cancels in the middle of the queue are skipped one by one until the head reaches them.

## D-5 — Instant empty checks: the volume tracker  *(original)*

**Problem:** knowing whether a level is empty would otherwise need a scan.

**Decision:** each level caches a counter, updated on every add, fill and cancel; "empty" = counter == 0.

**Rebuild notes:** the original called it `active_volume` and used it as a count. The rebuild splits it into `active_count` (live orders, used for the empty check) and `total_qty` (live quantity, used for `depth_at`). Every add, fill and cancel must update both. The differential test (P3.4) catches any drift.

## D-6 — Core engine: hybrid flat array + intrusive doubly-linked list  *(original)*

**Problem:** `std::map` allocates tree nodes and chases pointers. A pure flat array `PriceLevel*[MAX_PRICE_TICKS]` gives O(1) lookup, but walking a sparse book (e.g. 100.00 → 105.00 = 500 slots) means scanning empty slots.

**Decision:** both structures together.
1. **The array:** `PriceLevel*` indexed by price tick, one per side, for O(1) lookup on add and cancel.
2. **The list:** active (non-empty) levels are linked through `next_active` / `prev_active`. A level unlinks when it empties and links when it becomes non-empty.
3. **Matching** ignores the array: it starts at the best level and follows `next_active`, jumping straight over empty prices.

**Trade-offs:** PRO: O(1) exact-price lookup and O(1) step to the next active price. CON: 2 × 200,000 pointers = 3.2 MB (cheap). Linking a **new** level requires scanning the array from the new price toward the best price until an active neighbour is found. That is O(distance to best), not O(1). It was considered acceptable because adds usually land on existing levels. Refinement R2 replaces the scan with a bitmap and find-first-set.

**Rebuild notes:** list direction is `next_active` = toward worse prices (asks: higher, bids: lower), and the head is the best price.

## D-7 — O(1) cancellation lookups: pointer-based hash map  *(original)*

**Problem:** finding an order to cancel would otherwise need a scan.

**Decision:** `std::unordered_map<uint64_t, Order*> order_index_`. It stores the order's actual address inside the arena, so cancel = hash lookup → pointer → flip `is_active` → fix the counters.

**Trade-offs:** PRO: O(1) cancel with no scanning. CON: `unordered_map` allocates a node per insert, so **the hot path is not allocation-free** while this exists (the resume says "zero-allocation", which is not yet true). Mitigation in the rebuild: `reserve(1 << 16)` to avoid rehashing. Refinement R1 replaces it with a flat array indexed by order id.

---

## D-8 — Prices as integer ticks; fixed price grid  *(rebuild)*

**Decision:** `Price = int64_t` ticks, 1 tick = 0.01. `MAX_PRICE_TICKS = 200'000` (price ceiling 1999.99) as a `constexpr` in `types.h`. Valid prices are `1 … MAX_PRICE_TICKS-1`; anything else is rejected as `InvalidPrice`.
**Why:** floating-point equality and ordering bugs; the flat array needs a bounded integer index.

## D-9 — Template callbacks, not `std::function`  *(original guide, kept)*

**Decision:** `submit` takes `Sink&& on_trade` as a template parameter. **Why:** `std::function` type-erases and may heap-allocate; a template call inlines with zero overhead.

## D-10 — Order type semantics  *(rebuild, confirmed by the owner)*

**Decision:** every order carries a price. `Limit` = match whatever crosses, rest the remainder. `Market` = match whatever crosses at the same or a better price (the price is a protective cap), **discard** the remainder (IOC). Trades execute at the resting (maker) order's price. There are no trader ids, so there is no self-trade prevention (see R7).
**Why:** the owner remembered market orders having a price and matching "same or better". The original guide's `match_market_order` only covered the incoming side; aggressive limit orders crossing the spread also need to match before resting, or the book could end up crossed.

## D-11 — `cancel(order_id)` only  *(rebuild)*

**Decision:** cancel takes just the id. **Why:** the index already knows the side and price; passing the side was redundant and invited mismatches.

## D-12 — Two engines side by side, one concept, one test suite  *(rebuild)*

**Decision:** `BaselineOrderBook` (STL) and `FastOrderBook` both satisfy `nm::OrderBookLike` (a C++20 concept, so no virtual dispatch). Tests are GoogleTest `TYPED_TEST`s; benchmarks are `BENCHMARK_TEMPLATE`s.
**Baseline choice:** `std::map` of `std::deque` (not `std::vector` with front-erase), so the comparison is honest. An interviewer asking "did you strawman the baseline?" gets a good answer.

## D-13 — Level objects persist; reset-on-empty; no compaction  *(rebuild)*

**Decision:** a `PriceLevel` (and its 4096-slot `ArenaArray`, 128 KB) is allocated from the arena the first time a (side, price) is used, and is **never freed**. When a level's `active_count` reaches 0, it unlinks and its array resets (`head_ = size_ = 0`). This is safe because no live order (and hence no index pointer) remains in it. There is **no compaction** of levels that stay non-empty (the owner confirmed the original had none).
**Why:** without the reset, `size_` only ever grows, and every busy level would hit 4096 within seconds of a benchmark. The reset is O(1) and keeps all pointers valid. With the provided generator, the maximum slots used by any level are 116 / 545 / 936 for 10k / 1M / 10M events (Appendix A), well under 4096.
**Trade-off:** memory is (levels ever touched) × 128 KB (the 10M dataset touches 1486 levels → ~194 MB arena). R3 adds compaction later.

## D-14 — Dataset format and correctness oracle  *(rebuild)*

**Decision:** CSV with header `type,id,side,price,qty`; rows `A,id,B|S,price,qty` (limit), `M,id,B|S,price,qty` (market/IOC), `C,id,,,` (cancel). `scripts/gen_orders.py` generates a stream **and** its expected outcome by running a simple Python matcher alongside. Checksum: word-wise FNV over `(buy_id, sell_id, price, qty)` per trade (formula in the script docstring and in `trade_checksum.h`).
**Why:** a third, independent implementation. Any bug must fool two engines *and* the oracle. The oracle itself was verified against a brute-force matcher.

## D-15 — Measurement methodology  *(rebuild, owner asked for "orders in a set time")*

**Decision:** report three things:
1. **Throughput** = replay a fixed dataset, time it, and get events/sec (the median of ≥ 5 runs). This is the same quantity as "orders processed in a set amount of time", but timing fixed work is more reproducible (identical work every run, and the checksum verifies every run).
2. **Latency percentiles** (p50 / p90 / p99 / p99.9 / max) from per-event `rdtsc` timing in a *separate* run. Throughput alone hides tail latency, which is what HFT interviewers ask about.
3. **Google Benchmark microbenchmarks** for isolated operations.

**Constraints:** WSL2 cannot pin CPU frequency (no cpupower), and Windows may schedule the WSL VM on E-cores of the hybrid i5-13420H. Mitigation: plugged in, Windows "Best performance", many repetitions, medians, and conditions recorded with every number. Numbers from the old machine (84 ns → sub-40 ns) are not comparable and are not reused.

## D-16 — Cache measurement via cachegrind  *(rebuild)*

**Decision:** use `perf stat` hardware counters if P0.1 shows they work; otherwise (expected on WSL2) use `valgrind --tool=cachegrind --cache-sim=yes`, which **simulates** L1/LL caches. Always say which tool produced a number. Callgrind + gprof2dot produces a *call graph*, not a flame graph. Call it that.

## D-17 — SPSC ring buffer details  *(rebuild)*

**Decision:** `SPSCRingBuffer<T, Capacity>` (templated on the element type so it carries both `OrderEvent` and `Trade`). Power-of-two capacity with `& mask` indexing (the owner thinks the original used `%`; mask is the standard improvement and costs nothing). One slot is left empty to tell full from empty. `head_` and `tail_` are `alignas(64)` to avoid false sharing. Acquire/release contract as in P6.1. Always heap-allocated (it is MBs).

## D-18 — Pipeline topology  *(rebuild, confirmed by the owner)*

**Decision:** three threads: mmap reader/parser → `SPSC<OrderEvent>` → engine → `SPSC<Trade>` → consumer (checksum). An `EventType::End` event, then a `qty == 0` sentinel trade, shuts it down. Thread pinning is optional via `--pin` (it pins WSL2 virtual CPUs, not physical cores).

## D-19 — Tooling  *(rebuild)*

**Decision:** C++20, CMake ≥ 3.21 with `CMakePresets.json` (debug = ASan+UBSan, release, tsan, ci), GoogleTest 1.15.2 and Google Benchmark 1.8.3 via FetchContent (git, shallow), with an offline fallback through `FETCHCONTENT_SOURCE_DIR_*`. GitHub Actions CI builds and tests (no benchmarks in CI; no Docker).

## D-20 — Agents never commit  *(owner's instruction)*

**Decision:** agents stop at the end of a sub-phase, update the ledger and *suggest* a commit message. The human reviews and commits.

## D-21 — Level pointer arrays live in the arena and must be nulled  *(rebuild)*

**Decision:** the two `PriceLevel*[MAX_PRICE_TICKS]` arrays (1.6 MB each) are allocated from the arena in the constructor (and again in `clear()`), then explicitly filled with `nullptr`.
**Why:** `aligned_alloc` memory is uninitialised, so garbage pointers would crash. A `std::array` member would make `FastOrderBook` 3.2 MB and overflow the stack.
