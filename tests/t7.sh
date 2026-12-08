#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"

if (( $# > 2 )); then
    printf 'Usage: bash %s [port] [build-dir]\n' "$0" >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
mkdir -p -- "$root/results"
series_dir=$(mktemp -d "$root/results/t7-series-XXXXXX")
csv="$series_dir/bench.csv"
printf 'T7 results: %s\n' "$csv"

for clients in 1 5 10; do
    (
        test_start T7 "$@"
        # Кожна серія має свіжий сервер і помічника. Усі рядки йдуть в один CSV.
        printf 'N=%s %s\n' "$clients" "$run_dir" >> "$series_dir/runs.txt"
        timeout --kill-after=3s 520s "$build_dir/bench" \
            --port "$port" --clients "$clients" --probes 50 --out "$csv"
    )
done

cat "$csv"
