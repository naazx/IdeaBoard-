#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"
test_start T2 "$@"

ids=(B C A)
client_jobs=()
for id in "${ids[@]}"; do
    timeout --kill-after=3s 55s "$build_dir/client" --port "$port" --id "$id" \
        --script "$root/scenarios/$id.txt" > "$id.stdout" 2> "$id.stderr" &
    client_jobs+=("$!")
    jobs_to_stop+=("$!")
done

for i in "${!ids[@]}"; do
    id=${ids[i]}
    job=${client_jobs[i]}
    status=0
    wait "$job" || status=$?
    test_forget_job "$job"
    if (( status != 0 )); then
        printf 'T2: client %s failed; see %s/%s.stderr\n' "$id" "$run_dir" "$id" >&2
        exit 1
    fi
done

bash "$root/tests/check_t2.sh" A.stdout B.stdout C.stdout results/ranking.csv
