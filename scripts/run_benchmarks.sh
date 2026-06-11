#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

cmake --preset release
cmake --build --preset release -j

mkdir -p data results
if [[ ! -f data/orders_1m.csv || ! -f data/orders_1m.csv.expected.json ]]; then
    python3 scripts/gen_orders.py --events 1000000 --seed 42 --out data/orders_1m.csv
fi
if [[ ! -f data/orders_10m.csv || ! -f data/orders_10m.csv.expected.json ]]; then
    python3 scripts/gen_orders.py --events 10000000 --seed 1 --out data/orders_10m.csv
fi

run_date="$(date +%F)"
micro_json="results/micro_${run_date}.json"
throughput_jsonl="results/throughput.jsonl"

./build/release/benchmarks/bench_order_book \
    --benchmark_format=json \
    --benchmark_out="$micro_json" \
    --benchmark_repetitions=10 \
    --benchmark_report_aggregates_only=true

./build/release/benchmarks/bench_throughput \
    --input data/orders_1m.csv --engine both --runs 5 --latency \
    --json "$throughput_jsonl"
./build/release/benchmarks/bench_throughput \
    --input data/orders_10m.csv --engine both --runs 5 --latency \
    --json "$throughput_jsonl"

python3 - "$micro_json" "$throughput_jsonl" <<'PY'
import json
import sys

micro_path, throughput_path = sys.argv[1:]
with open(micro_path, encoding="utf-8") as source:
    micro = json.load(source)

micro_medians = {}
for result in micro.get("benchmarks", []):
    if result.get("aggregate_name") != "median":
        continue
    name = result.get("run_name", result["name"]).split("<", 1)[0]
    engine = "fast" if "FastOrderBook" in result["name"] else "baseline"
    micro_medians[(name, engine)] = result["cpu_time"] / 10_000

benchmark_names = (
    "BM_AddResting",
    "BM_CancelResting",
    "BM_MatchSweep",
    "BM_ReplayFixture",
)
expected_micro_keys = {
    (name, engine)
    for name in benchmark_names
    for engine in ("baseline", "fast")
}
if set(micro_medians) != expected_micro_keys:
    raise SystemExit(
        f"expected median aggregates for 4 benchmarks × 2 engines in {micro_path}"
    )

with open(throughput_path, encoding="utf-8") as source:
    throughput_rows = [json.loads(line) for line in source if line.strip()]
latest_throughput = throughput_rows[-4:]
expected_throughput_keys = {
    (dataset, engine)
    for dataset in ("orders_1m.csv", "orders_10m.csv")
    for engine in ("baseline", "fast")
}
if {
    (row["dataset"], row["engine"]) for row in latest_throughput
} != expected_throughput_keys:
    raise SystemExit(
        f"expected JSON throughput rows for both engines and both datasets in {throughput_path}"
    )
if any(row["p50_ns"] is None or row["p99_ns"] is None for row in latest_throughput):
    raise SystemExit("latency percentiles are missing from the latest throughput JSON rows")

print("\nBenchmark summary")
print("Microbenchmarks — median CPU ns/op")
print(f"{'Benchmark':<20} {'Baseline':>12} {'Fast':>12} {'Speedup':>10}")
for name in benchmark_names:
    baseline = micro_medians[(name, "baseline")]
    fast = micro_medians[(name, "fast")]
    print(f"{name:<20} {baseline:>12.2f} {fast:>12.2f} {baseline / fast:>9.3f}x")

print("\nDataset throughput and latency")
print(f"{'Dataset':<16} {'Engine':<10} {'Median ev/s':>14} {'p50 ns':>12} {'p99 ns':>12}")
for row in latest_throughput:
    print(
        f"{row['dataset']:<16} {row['engine']:<10} "
        f"{row['median_eps']:>14.2f} {row['p50_ns']:>12.2f} {row['p99_ns']:>12.2f}"
    )
print(f"\nMicrobenchmark JSON: {micro_path}")
print(f"Throughput JSONL:    {throughput_path}")
PY
