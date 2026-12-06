#!/usr/bin/env bash
set -euo pipefail

if (( $# > 2 )); then
    printf 'Usage: bash %s [port] [build-dir]\n' "$0" >&2
    exit 2
fi

port=${1:-50707}
if [[ ! $port =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
    printf 'T2: invalid port %s\n' "$port" >&2
    exit 2
fi

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd -- "$root"
build_dir=$(cd -- "${2:-build}" && pwd)
for executable in server client tally; do
    if [[ ! -x $build_dir/$executable ]]; then
        printf 'T2: missing executable %s/%s\n' "$build_dir" "$executable" >&2
        exit 2
    fi
done

mkdir -p -- "$root/results"
run_dir=$(mktemp -d "$root/results/t2-XXXXXX")
cd -- "$run_dir"
printf 'T2 files: %s\n' "$run_dir"

jobs_to_stop=()
cleanup() {
    local pid
    for pid in "${jobs_to_stop[@]}"; do
        kill -TERM "$pid" 2>/dev/null || true
    done
    for pid in "${jobs_to_stop[@]}"; do
        wait "$pid" 2>/dev/null || true
    done
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# $$ зберігається після exec, тому HELLO можна звірити з PID саме нашого сервера.
timeout --kill-after=3s 100s bash -c 'printf "%s\n" "$$" > server.pid; exec "$@"' _ \
    "$build_dir/server" --port "$port" --tally "$build_dir/tally" \
    --logs logs --results results > server.stdout 2> server.stderr &
server_job=$!
jobs_to_stop+=("$server_job")

wait_for_server() {
    local deadline=$((SECONDS + 8)) expected_pid reply fd
    while (( SECONDS < deadline )); do
        if ! kill -0 "$server_job" 2>/dev/null; then
            return 1
        fi
        if [[ -s server.pid ]] && { exec {fd}<>"/dev/tcp/127.0.0.1/$port"; } 2>/dev/null; then
            expected_pid=$(<server.pid)
            if ! {
                printf 'REQ;1;L10;HELLO\n' >&"$fd" &&
                IFS= read -r -t 5 reply <&"$fd" &&
                [[ $reply == "RES;1;OK;HELLO;L10;$expected_pid;IDLE" ]] &&
                printf 'REQ;2;L10;QUIT\n' >&"$fd" &&
                IFS= read -r -t 5 reply <&"$fd" &&
                [[ $reply == 'RES;2;OK;BYE' ]]
            }; then
                exec {fd}>&-
                return 1
            fi
            exec {fd}>&-
            return 0
        fi
        # Пауза обмежує частоту спроб. Готовність визначає відповідь HELLO.
        sleep 0.05
    done
    return 1
}

if ! wait_for_server; then
    printf 'T2: server on 127.0.0.1:%s did not confirm readiness; see %s/server.stderr\n' \
        "$port" "$run_dir" >&2
    exit 1
fi

for id in B C A; do
    timeout --kill-after=3s 55s "$build_dir/client" --port "$port" --id "$id" \
        --script "$root/scenarios/$id.txt" > "$id.stdout" 2> "$id.stderr" &
    jobs_to_stop+=("$!")
done

ids=(B C A)
for i in "${!ids[@]}"; do
    id=${ids[i]}
    job_index=$((i + 1))
    if wait "${jobs_to_stop[job_index]}"; then
        unset 'jobs_to_stop[job_index]'
    else
        unset 'jobs_to_stop[job_index]'
        printf 'T2: client %s failed; see %s/%s.stderr\n' "$id" "$run_dir" "$id" >&2
        exit 1
    fi
done

bash "$root/tests/check_t2.sh" A.stdout B.stdout C.stdout results/ranking.csv
