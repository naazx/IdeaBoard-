#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"
test_start T6 "$@"

test_open_client A A
test_expect_hello A A
if ! tally_pid=$(test_tally_pid); then
    printf 'T6: could not identify one tally child for server PID %s\n' "$server_pid" >&2
    exit 1
fi

printf 'PROBE before-%s\n' "$server_pid" >&"$client_input"
test_wait_line A.stdout "^< RES;2;OK;PROBE;before-$server_pid$" 12
kill -TERM "$tally_pid"

# Очікуємо завершення помічника, щоб PROBE не обігнав доставку сигналу.
deadline=$((SECONDS + 5))
while state=$(ps -p "$tally_pid" -o stat=) && [[ ! $state =~ ^[[:space:]]*Z ]]; do
    if (( SECONDS >= deadline )); then
        printf 'T6: tally PID %s did not exit after TERM\n' "$tally_pid" >&2
        exit 1
    fi
    sleep 0.05
done

printf 'PROBE after-%s\n' "$server_pid" >&"$client_input"
test_wait_line A.stdout '^< RES;3;ERR;HELPER_ERROR$' 12
printf 'LIST\n' >&"$client_input"
test_wait_line A.stdout '^< RES;4;OK;LIST;IDLE;0$'
test_quit_client A "$client_input" "$client_job"
printf 'T6: stopped tally produced HELPER_ERROR, and LIST still worked\n'
