#!/bin/bash

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: ./benchmark.sh [dataset ...]

Runs the release build on one or more benchmark datasets, verifies output,
and prints both total runtime and SIMULATOR_TIMING breakdowns.

Examples:
  ./benchmark.sh
  ./benchmark.sh prefix
  ./benchmark.sh many subprefix
EOF
}

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi

if [ "$#" -eq 0 ]; then
    DATASETS=(prefix many subprefix)
else
    DATASETS=("$@")
fi

for dataset in "${DATASETS[@]}"; do
    if [ ! -d "bench/$dataset" ]; then
        echo "Unknown dataset: $dataset" >&2
        exit 1
    fi
done

make release >/dev/null

RUN_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/bgp-bench.XXXXXX")"
trap 'rm -rf "$RUN_ROOT"' EXIT

echo "Benchmark run root: $RUN_ROOT"
echo ""

for dataset in "${DATASETS[@]}"; do
    dataset_dir="bench/$dataset"
    expected="$dataset_dir/ribs.csv"
    actual="$RUN_ROOT/${dataset}.csv"
    stdout_log="$RUN_ROOT/${dataset}.stdout"
    stderr_log="$RUN_ROOT/${dataset}.stderr"

    echo "== Dataset: $dataset =="

    SIMULATOR_TIMING=1 ./simulator "$dataset_dir" "$actual" >"$stdout_log" 2>"$stderr_log"
    bash bench/compare_output.sh "$expected" "$actual" >/dev/null

    total_ms="$(awk '/Elapsed time:/ { print $(NF-1) }' "$stdout_log" | tail -n 1)"
    if [ -z "$total_ms" ]; then
        echo "Failed to read total elapsed time for $dataset" >&2
        exit 1
    fi

    echo "Total: ${total_ms} ms"
    echo "Timing breakdown:"
    sed -n 's/^\[timing\] /  /p' "$stderr_log"
    echo ""
done
