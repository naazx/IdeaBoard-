#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"
test_start T3 "$@"

declare -A inputs jobs
for id in A B C; do
    test_open_client "$id" "$id"
    inputs[$id]=$client_input
    jobs[$id]=$client_job
    test_expect_hello "$id" "$id"
done

printf 'START 60000 60000\n' >&"${inputs[A]}"
test_wait_line A.stdout '^< RES;2;OK;STARTED;60000;60000$'
for id in A B C; do
    test_wait_line "$id.stdout" '^< EVT;PHASE;IDEAS;60000$'
done

printf 'ADD I1 Shared idea\n' >&"${inputs[A]}" &
add_a=$!
printf 'ADD I1 Shared idea\n' >&"${inputs[B]}" &
add_b=$!
printf 'LIST\n' >&"${inputs[C]}"
wait "$add_a"
wait "$add_b"

test_wait_line A.stdout '^< RES;3;(OK;ADDED;I1|ERR;DUPLICATE)$'
test_wait_line B.stdout '^< RES;2;(OK;ADDED;I1|ERR;DUPLICATE)$'
test_wait_line C.stdout '^< RES;2;OK;LIST;IDEAS;(0|1;I1\|[AB]\|Shared idea)$'

if grep -Fxq '< RES;3;OK;ADDED;I1' A.stdout && grep -Fxq '< RES;2;ERR;DUPLICATE' B.stdout; then
    winner=A
    winner_ref='A,REQ:3'
    loser_ref='B,REQ:2'
elif grep -Fxq '< RES;3;ERR;DUPLICATE' A.stdout && grep -Fxq '< RES;2;OK;ADDED;I1' B.stdout; then
    winner=B
    winner_ref='B,REQ:2'
    loser_ref='A,REQ:3'
else
    printf 'T3: expected exactly one successful ADD\n' >&2
    exit 1
fi

printf 'LIST\n' >&"${inputs[C]}"
test_wait_line C.stdout "^< RES;3;OK;LIST;IDEAS;1;I1\\|$winner\\|Shared idea$"
test_wait_line logs/journal_server.csv "^[^,]+,[^,]+,[0-9]+,server,$winner_ref,ADD,OK$"
test_wait_line logs/journal_server.csv "^[^,]+,[^,]+,[0-9]+,server,$loser_ref,ADD,ERR:DUPLICATE$"

for id in A B C; do
    test_quit_client "$id" "${inputs[$id]}" "${jobs[$id]}"
done
printf 'T3: only %s created I1, and C saw one consistent idea\n' "$winner"
