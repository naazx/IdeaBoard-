#!/usr/bin/env bash

test_start() {
    test_name=$1
    shift
    if (( $# > 2 )); then
        printf 'Usage: bash %s [port] [build-dir]\n' "$0" >&2
        return 2
    fi

    port=${1:-50707}
    if [[ ! $port =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
        printf '%s: invalid port %s\n' "$test_name" "$port" >&2
        return 2
    fi

    root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
    cd -- "$root"
    if ! build_dir=$(cd -- "${2:-build}" && pwd); then
        return 2
    fi
    local executable server_timeout=100s executables=(server tally)
    if [[ $test_name == T7 ]]; then
        executables+=(bench)
        server_timeout=540s
    else
        executables+=(client)
    fi
    for executable in "${executables[@]}"; do
        if [[ ! -x $build_dir/$executable ]]; then
            printf '%s: missing executable %s/%s\n' "$test_name" "$build_dir" "$executable" >&2
            return 2
        fi
    done

    mkdir -p -- "$root/results"
    run_dir=$(mktemp -d "$root/results/${test_name,,}-XXXXXX")
    cd -- "$run_dir"
    printf '%s files: %s\n' "$test_name" "$run_dir"

    jobs_to_stop=()
    trap test_cleanup EXIT
    trap 'exit 130' INT
    trap 'exit 143' TERM

    # Після exec процес зберігає PID, який повертатиме в HELLO.
    timeout --kill-after=3s "$server_timeout" bash -c 'printf "%s\n" "$$" > server.pid; exec "$@"' _ \
        "$build_dir/server" --port "$port" --tally "$build_dir/tally" \
        --logs logs --results results > server.stdout 2> server.stderr &
    server_job=$!
    jobs_to_stop+=("$server_job")

    if ! test_wait_for_server; then
        printf '%s: server on 127.0.0.1:%s did not confirm readiness; see %s/server.stderr\n' \
            "$test_name" "$port" "$run_dir" >&2
        return 1
    fi
    server_pid=$(<server.pid)
}

test_cleanup() {
    local pid
    for pid in "${jobs_to_stop[@]}"; do
        kill -TERM "$pid" 2>/dev/null || true
    done
    for pid in "${jobs_to_stop[@]}"; do
        wait "$pid" 2>/dev/null || true
    done
}

test_forget_job() {
    local index
    for index in "${!jobs_to_stop[@]}"; do
        if [[ ${jobs_to_stop[index]} == "$1" ]]; then
            unset 'jobs_to_stop[index]'
            return 0
        fi
    done
    return 0
}

test_wait_for_server() {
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
        sleep 0.05
    done
    return 1
}

# Інтерактивний клієнт читає команди з FIFO. Усі три сеанси можна тримати відкритими одночасно.
test_open_client() {
    local id=$1 label=$2 input_fd
    mkfifo -- "$label.stdin"
    exec {input_fd}<>"$label.stdin"
    timeout --kill-after=3s 40s bash -c 'printf "%s\n" "$$" > "$1"; shift; exec "$@"' _ \
        "$label.pid" stdbuf -oL -eL "$build_dir/client" --port "$port" --id "$id" \
        < "$label.stdin" > "$label.stdout" 2> "$label.stderr" &
    client_job=$!
    client_input=$input_fd
    jobs_to_stop+=("$client_job")
}

test_wait_line() {
    local file=$1 pattern=$2 deadline=$((SECONDS + ${3:-6}))
    while (( SECONDS < deadline )); do
        if [[ -f $file ]] && grep -Eq -- "$pattern" "$file"; then
            return 0
        fi
        sleep 0.05
    done
    printf '%s: expected %s in %s/%s\n' "$test_name" "$pattern" "$run_dir" "$file" >&2
    return 1
}

test_expect_hello() {
    local id=$1 label=$2
    test_wait_line "$label.stdout" "^< RES;1;OK;HELLO;$id;$server_pid;IDLE$"
}

test_tally_pid() {
    local pid
    pid=$(ps --ppid "$server_pid" -o pid=,comm= | awk '$2 == "tally" { print $1 }') || return 1
    if [[ ! $pid =~ ^[1-9][0-9]*$ ]]; then
        return 1
    fi
    printf '%s\n' "$pid"
}

test_quit_client() {
    local label=$1 input_fd=$2 job=$3 status=0
    printf 'QUIT\n' >&"$input_fd"
    exec {input_fd}>&-
    wait "$job" || status=$?
    test_forget_job "$job"
    if (( status != 0 )); then
        printf '%s: client %s failed; see %s/%s.stderr\n' "$test_name" "$label" "$run_dir" "$label" >&2
        return 1
    fi
    test_wait_line "$label.stdout" '^< RES;[0-9]+;OK;BYE$'
}
