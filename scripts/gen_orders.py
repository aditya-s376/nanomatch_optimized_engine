#!/usr/bin/env python3
"""
NanoMatch order-flow generator + reference matching oracle.

Writes two files:
  <out>                 CSV event stream (format frozen in DECISIONS.md, D-14)
  <out>.expected.json   what a correct engine MUST produce for that stream
                        (trade count, traded qty, FNV checksum, final book state)

The oracle is a deliberately simple, obviously-correct price-time-priority
matcher written in Python. Both C++ engines (BaselineOrderBook and
FastOrderBook) are checked against it, so a bug has to fool two independent
implementations to slip through.

CSV format (one event per line, first line is the header):
    type,id,side,price,qty
    A,1,B,9995,40      add LIMIT   order: match what crosses, rest the remainder
    M,2,S,9800,120     MARKET (IOC) order with price cap: match what crosses,
                       discard the remainder (never rests)
    C,1,,,             cancel order id 1 (side/price/qty empty)
side: B = buy, S = sell. price: integer ticks (1 tick = 0.01). qty > 0.

Matching rules (must be identical in every engine):
  * Buy  matches asks with price <= order price, lowest ask first.
  * Sell matches bids with price >= order price, highest bid first.
  * Within one price level: FIFO (earliest resting order first).
  * Trade price = the RESTING (maker) order's price.
  * LIMIT remainder rests at its price; MARKET remainder is discarded.
  * Cancel of an unknown / already filled / already cancelled id is a no-op.

Checksum (FNV-1a style, word-wise, uint64 wrap-around):
    h = 0xcbf29ce484222325
    for each trade in emission order:
        for v in (buy_id, sell_id, price, qty):
            h = ((h ^ v) * 0x100000001b3) mod 2^64

Usage:
    python3 scripts/gen_orders.py --events 1000000 --seed 42 --out data/orders_1m.csv
    python3 scripts/gen_orders.py --events 10000   --seed 7  --out data/orders_10k.csv
"""
import argparse
import heapq
import json
import random
import sys
import time
from collections import deque

MASK64 = (1 << 64) - 1
FNV_OFFSET = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3

MAX_PRICE_TICKS = 200_000   # must match src/core/types.h
LEVEL_CAPACITY = 4096       # must match src/core/types.h
ORDER_BYTES = 32            # expected sizeof(nm::Order) in the fast engine


class Level:
    __slots__ = ("q", "live", "slots")

    def __init__(self):
        self.q = deque()   # entries are [id, qty]; qty == 0 means tombstone (cancelled)
        self.live = 0      # number of live orders at this level
        self.slots = 0     # slots used since the level was last empty (mirrors ArenaArray size_)


class OracleBook:
    def __init__(self):
        self.levels = {"B": {}, "S": {}}
        self.heaps = {"B": [], "S": []}       # B: -price, S: price (lazy deletion)
        self.live = {}                        # id -> (side, price, entry)
        self.live_ids = []                    # for O(1) random choice
        self.live_pos = {}
        self.h = FNV_OFFSET
        self.trades = 0
        self.traded_qty = 0
        self.max_level_slots = 0
        self.levels_touched = set()

    # ---- live-id bookkeeping (only used by the generator to pick cancels) ----
    def _add_live(self, oid, side, price, entry):
        self.live[oid] = (side, price, entry)
        self.live_pos[oid] = len(self.live_ids)
        self.live_ids.append(oid)

    def _remove_live(self, oid):
        del self.live[oid]
        pos = self.live_pos.pop(oid)
        last = self.live_ids.pop()
        if last != oid:
            self.live_ids[pos] = last
            self.live_pos[last] = pos

    # ---- book helpers ----
    def best(self, side):
        heap, levels = self.heaps[side], self.levels[side]
        while heap:
            p = -heap[0] if side == "B" else heap[0]
            if p in levels:
                return p
            heapq.heappop(heap)
        return None

    def _drop_level(self, side, price):
        del self.levels[side][price]   # heap entry removed lazily

    def _trade(self, buy_id, sell_id, price, qty):
        h = self.h
        for v in (buy_id, sell_id, price, qty):
            h = ((h ^ v) * FNV_PRIME) & MASK64
        self.h = h
        self.trades += 1
        self.traded_qty += qty

    # ---- public API ----
    def submit(self, oid, side, price, qty, is_limit):
        opp = "S" if side == "B" else "B"
        opp_levels = self.levels[opp]
        while qty > 0:
            bp = self.best(opp)
            if bp is None:
                break
            if side == "B" and bp > price:
                break
            if side == "S" and bp < price:
                break
            lvl = opp_levels[bp]
            q = lvl.q
            while qty > 0 and q:
                entry = q[0]
                if entry[1] == 0:          # tombstone
                    q.popleft()
                    continue
                fill = min(qty, entry[1])
                if side == "B":
                    self._trade(oid, entry[0], bp, fill)
                else:
                    self._trade(entry[0], oid, bp, fill)
                qty -= fill
                entry[1] -= fill
                if entry[1] == 0:
                    q.popleft()
                    lvl.live -= 1
                    self._remove_live(entry[0])
            if lvl.live == 0:
                self._drop_level(opp, bp)
        if qty > 0 and is_limit:
            levels = self.levels[side]
            lvl = levels.get(price)
            if lvl is None:
                lvl = Level()
                levels[price] = lvl
                heapq.heappush(self.heaps[side], -price if side == "B" else price)
            entry = [oid, qty]
            lvl.q.append(entry)
            lvl.live += 1
            lvl.slots += 1
            if lvl.slots > self.max_level_slots:
                self.max_level_slots = lvl.slots
            self.levels_touched.add((side, price))
            self._add_live(oid, side, price, entry)
            return qty
        return 0

    def cancel(self, oid):
        rec = self.live.get(oid)
        if rec is None:
            return False
        side, price, entry = rec
        entry[1] = 0
        lvl = self.levels[side][price]
        lvl.live -= 1
        self._remove_live(oid)
        if lvl.live == 0:
            self._drop_level(side, price)
        return True

    def total_qty(self, side):
        return sum(e[1] for lvl in self.levels[side].values() for e in lvl.q)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--events", type=int, default=1_000_000)
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("--out", required=True)
    ap.add_argument("--mid", type=int, default=10_000, help="starting mid price in ticks (10000 = 100.00)")
    ap.add_argument("--band", type=int, default=200, help="max distance from mid for passive prices, in ticks")
    ap.add_argument("--target-live", type=int, default=20_000, help="cancel harder when more orders than this rest")
    args = ap.parse_args()

    if not (args.band + 2 < args.mid < MAX_PRICE_TICKS - args.band - 2):
        sys.exit("mid/band out of range for MAX_PRICE_TICKS")

    rng = random.Random(args.seed)
    book = OracleBook()
    mid = args.mid
    next_id = 1
    counts = {"A": 0, "M": 0, "C": 0, "cancel_ok": 0, "cancel_miss": 0, "rested": 0}
    t0 = time.time()

    with open(args.out, "w", buffering=1 << 20) as f:
        f.write("type,id,side,price,qty\n")
        for _ in range(args.events):
            # slow random walk of the mid price
            r = rng.random()
            if r < 0.01:
                mid = min(mid + 1, MAX_PRICE_TICKS - args.band - 3)
            elif r < 0.02:
                mid = max(mid - 1, args.band + 3)

            p_cancel = 0.30 if len(book.live_ids) < args.target_live else 0.60
            u = rng.random()
            if u < p_cancel and book.live_ids:
                # cancel: mostly a live order, sometimes a stale/unknown id (must be a no-op)
                if rng.random() < 0.05:
                    oid = rng.randint(1, next_id)          # may be filled / never existed
                else:
                    oid = book.live_ids[rng.randrange(len(book.live_ids))]
                ok = book.cancel(oid)
                counts["C"] += 1
                counts["cancel_ok" if ok else "cancel_miss"] += 1
                f.write(f"C,{oid},,,\n")
                continue

            side = "B" if rng.random() < 0.5 else "S"
            oid = next_id
            next_id += 1
            if u < p_cancel + 0.10:
                # MARKET (IOC) with a protective price cap `band` ticks through the mid
                qty = rng.randint(1, 200)
                price = mid + args.band if side == "B" else mid - args.band
                book.submit(oid, side, price, qty, is_limit=False)
                counts["M"] += 1
                f.write(f"M,{oid},{side},{price},{qty}\n")
            else:
                qty = rng.randint(1, 100)
                if rng.random() < 0.12:
                    # aggressive limit: may cross the spread
                    off = rng.randint(0, 3)
                    price = mid + off if side == "B" else mid - off
                else:
                    k = min(args.band, int(rng.expovariate(1 / 6.0)))
                    price = mid - 1 - k if side == "B" else mid + 1 + k
                rested = book.submit(oid, side, price, qty, is_limit=True)
                counts["A"] += 1
                if rested:
                    counts["rested"] += 1
                f.write(f"A,{oid},{side},{price},{qty}\n")

    bb, ba = book.best("B"), book.best("S")
    expected = {
        "events": args.events,
        "seed": args.seed,
        "adds": counts["A"],
        "markets": counts["M"],
        "cancels": counts["C"],
        "cancels_ok": counts["cancel_ok"],
        "cancels_miss": counts["cancel_miss"],
        "adds_that_rested": counts["rested"],
        "trades": book.trades,
        "traded_qty": book.traded_qty,
        "checksum": f"0x{book.h:016x}",
        "final_best_bid": bb,
        "final_best_ask": ba,
        "final_live_orders": len(book.live),
        "final_bid_levels": len(book.levels["B"]),
        "final_ask_levels": len(book.levels["S"]),
        "final_bid_qty": book.total_qty("B"),
        "final_ask_qty": book.total_qty("S"),
        "max_level_slots": book.max_level_slots,
        "levels_touched": len(book.levels_touched),
        "fast_engine_min_arena_mb": round(len(book.levels_touched) * LEVEL_CAPACITY * ORDER_BYTES / 2**20 + 8, 1),
    }
    with open(args.out + ".expected.json", "w") as f:
        json.dump(expected, f, indent=2)

    print(json.dumps(expected, indent=2))
    print(f"generated in {time.time() - t0:.1f}s -> {args.out}", file=sys.stderr)
    if book.max_level_slots >= LEVEL_CAPACITY:
        print(f"WARNING: a level used {book.max_level_slots} slots >= LEVEL_CAPACITY={LEVEL_CAPACITY}; "
              "the fast engine would reject orders (LevelFull). Lower --events or raise --target-live churn.",
              file=sys.stderr)
        sys.exit(2)


if __name__ == "__main__":
    main()
