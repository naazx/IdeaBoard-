#!/usr/bin/env bash
set -euo pipefail
source "$(dirname -- "${BASH_SOURCE[0]}")/test_common.sh"
test_start T4 "$@"

test_open_client B B
b_input=$client_input
b_job=$client_job
test_expect_hello B B

# Сире TCP-з'єднання потрібне для кадрів, які консольний клієнт може відхилити сам.
exec {wire}<>"/dev/tcp/127.0.0.1/$port"
expect_response() {
    local expected=$1 reply
    while IFS= read -r -t 5 reply <&"$wire"; do
        printf '< %s\n' "$reply" >> A.protocol
        if [[ $reply == EVT\;* ]]; then continue; fi
        if [[ $reply == "$expected" ]]; then return 0; fi
        printf 'T4: expected %s, got %s\n' "$expected" "$reply" >&2
        return 1
    done
    printf 'T4: no response for %s\n' "$expected" >&2
    return 1
}
exchange() {
    printf '> %s\n' "$1" >> A.protocol
    printf '%s\n' "$1" >&"$wire"
    expect_response "$2"
}

exchange 'REQ;1;A;HELLO' "RES;1;OK;HELLO;A;$server_pid;IDLE"
exchange 'REQ;2;A;UNKNOWN' 'RES;2;ERR;UNKNOWN_OP'
exchange 'REQ;3;A;START;1;60000' 'RES;3;ERR;BAD_REQUEST'
exchange 'REQ;4;A;START;60000;60000' 'RES;4;OK;STARTED;60000;60000'
printf -v long_text '%081d' 0
exchange "REQ;5;A;ADD;I1;$long_text" 'RES;5;ERR;BAD_REQUEST'
exchange 'REQ;6;A;ADD;I1;Accepted idea' 'RES;6;OK;ADDED;I1'
exchange 'REQ;7;A;ADD;I1;Duplicate idea' 'RES;7;ERR;DUPLICATE'

printf -v oversized '%0513d' 0
printf '%s' "REQ;8;A;ADD;I2;$oversized" >&"$wire"
expect_response 'RES;0;ERR;BAD_REQUEST'
# read повертає 1 при EOF і >128 при тайм-ауті.
read_status=0
extra=
IFS= read -r -t 5 extra <&"$wire" || read_status=$?
exec {wire}>&-
if (( read_status != 1 )) || [[ -n $extra ]]; then
    printf 'T4: expected server EOF after the oversized frame\n' >&2
    exit 1
fi

printf 'LIST\n' >&"$b_input"
test_wait_line B.stdout '^< RES;2;OK;LIST;IDEAS;1;I1\|A\|Accepted idea$'
test_quit_client B "$b_input" "$b_job"
printf 'T4: invalid inputs rejected and the other connection stayed active\n'
