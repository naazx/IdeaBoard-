#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"
test_start T1 "$@"

declare -A inputs jobs
for id in A B C; do
    test_open_client "$id" "$id"
    inputs[$id]=$client_input
    jobs[$id]=$client_job
    test_expect_hello "$id" "$id"
done

tally_pid=$(ps --ppid "$server_pid" -o pid=,comm= | awk '$2 == "tally" { print $1 }')
if [[ ! $tally_pid =~ ^[1-9][0-9]*$ ]]; then
    printf 'T1: could not identify one tally child for server PID %s\n' "$server_pid" >&2
    exit 1
fi

process_ids=("$server_pid" "$tally_pid")
for id in A B C; do
    process_ids+=("$(<"$id.pid")")
done
pid_list=$(IFS=,; printf '%s' "${process_ids[*]}")
ps -p "$pid_list" -o pid=,ppid=,comm= > processes.txt
if [[ $(wc -l < processes.txt) -ne 5 ]]; then
    printf 'T1: expected five simultaneous processes; see %s/processes.txt\n' "$run_dir" >&2
    exit 1
fi

for id in A B C; do
    printf 'PROBE %s-%s\n' "$id" "$server_pid" >&"${inputs[$id]}"
done
for id in A B C; do
    token="$id-$server_pid"
    test_wait_line "$id.stdout" "^< RES;2;OK;PROBE;$token$" 12
done

evidence_missing=0
for id in A B C; do
    token="$id-$server_pid"
    # Контракт вимагає токен у двох журналах, але не задає конкретного поля для нього.
    pattern="PROBE.*[^[:alnum:]_-]$token([^[:alnum:]_-]|$)|(^|[^[:alnum:]_-])$token[^[:alnum:]_-].*PROBE"
    for role in server tally; do
        test_wait_line "logs/journal_$role.csv" "$pattern" 2 || evidence_missing=1
    done
    test_quit_client "$id" "${inputs[$id]}" "${jobs[$id]}"
done

cat processes.txt
if (( evidence_missing )); then
    printf 'T1: all tokens returned, but server or tally journal evidence is missing\n' >&2
    exit 1
fi
printf 'T1: five simultaneous processes and three PROBE tokens confirmed\n'
