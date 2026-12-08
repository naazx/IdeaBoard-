#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"
test_start T5 "$@"

declare -A inputs jobs
for id in A B C; do
    test_open_client "$id" "$id"
    inputs[$id]=$client_input
    jobs[$id]=$client_job
    test_expect_hello "$id" "$id"
done

# Завершуємо тільки запущений цим тестом клієнт B, не надсилаючи QUIT.
b_pid=$(<B.pid)
b_input=${inputs[B]}
if [[ ! $b_pid =~ ^[1-9][0-9]*$ ]]; then
    printf 'T5: invalid PID for client B\n' >&2
    exit 1
fi
kill -TERM "$b_pid"
exec {b_input}>&-
wait "${jobs[B]}" || true
test_forget_job "${jobs[B]}"
if grep -Eq '^> REQ;[0-9]+;B;QUIT$' B.stdout; then
    printf 'T5: B sent QUIT before disconnecting\n' >&2
    exit 1
fi
test_wait_line logs/journal_server.csv '^[^,]+,[^,]+,[0-9]+,server,B,[^,]+,[^,]+,DISCONNECT(:EOF|:ERROR)?$'

for id in A C; do
    printf 'LIST\n' >&"${inputs[$id]}"
    test_wait_line "$id.stdout" '^< RES;2;OK;LIST;IDLE;0$'
done

# Сервер може спершу записати DISCONNECT, а потім звільнити ID. Повторюємо лише за явного DUPLICATE.
for attempt in 1 2 3; do
    label=B-reconnect-$attempt
    test_open_client B "$label"
    test_wait_line "$label.stdout" "^< RES;1;(OK;HELLO;B;$server_pid;IDLE|ERR;DUPLICATE)$"
    if grep -Eq "^< RES;1;OK;HELLO;B;$server_pid;IDLE$" "$label.stdout"; then
        printf 'LIST\n' >&"$client_input"
        test_wait_line "$label.stdout" '^< RES;2;OK;LIST;IDLE;0$'
        test_quit_client "$label" "$client_input" "$client_job"
        for id in A C; do
            test_quit_client "$id" "${inputs[$id]}" "${jobs[$id]}"
        done
        printf 'T5: B disconnected without QUIT, A and C stayed active, B reconnected\n'
        exit 0
    fi
    kill -TERM "$client_job" 2>/dev/null || true
    exec {client_input}>&-
    wait "$client_job" || true
    test_forget_job "$client_job"
done

printf 'T5: B could not reclaim its client ID\n' >&2
exit 1
