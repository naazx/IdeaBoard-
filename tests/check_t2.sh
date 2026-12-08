#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 4 ]]; then
    printf 'Usage: bash %s A.stdout B.stdout C.stdout ranking.csv\n' "$0" >&2
    exit 2
fi

check_client() {
    local id=$1 capture=$2 expected actual events
    local ideas_event='PHASE;IDEAS;20000'
    expected=$(cat)

    if [[ ! -r $capture ]]; then
        printf 'T2 [%s]: cannot read %s\n' "$id" "$capture" >&2
        return 1
    fi

    # Номери запитів і PID не є частиною очікуваного рейтингу.
    actual=$(sed -nE "s/^< RES;[0-9]+;OK;HELLO;${id};[0-9]+;(IDLE|IDEAS)$/OK;HELLO/p; t; s/^< RES;[0-9]+;//p" "$capture")
    if ! diff -u --label "$id expected responses" --label "$id actual responses" \
        <(printf '%s\n' "$expected") <(printf '%s\n' "$actual"); then
        return 1
    fi

    # B і C можуть отримати IDEAS у HELLO, якщо під'єдналися після START.
    events=$(sed -nE 's/^< EVT;//p' "$capture")
    if [[ $id != A && $events != "$ideas_event"$'\n'* ]]; then
        if ! grep -Eq "^< RES;[0-9]+;OK;HELLO;${id};[0-9]+;IDEAS$" "$capture"; then
            printf 'T2 [%s]: no IDEAS phase in events or HELLO\n' "$id" >&2
            return 1
        fi
        events="$ideas_event"$'\n'"$events"
    fi
    diff -u --label "$id expected events" --label "$id actual events" \
        <(printf '%s\n' "$ideas_event" 'PHASE;VOTING;20000' 'PHASE;CLOSED;0' 'RESULT_READY;4;7') \
        <(printf '%s\n' "$events")
}

check_client A "$1" <<'EXPECTED'
OK;HELLO
OK;STARTED;20000;20000
OK;ADDED;I1
OK;VOTED;I1;2
OK;VOTED;I3;1
OK;RESULTS;7;I3=3,I4=2,I1=1,I2=1;TOP3=I3,I4,I1
ERR;BAD_STATE
OK;BYE
EXPECTED

check_client B "$2" <<'EXPECTED'
OK;HELLO
OK;ADDED;I2
OK;ADDED;I3
OK;VOTED;I2;2
OK;VOTED;I3;1
OK;VOTED;I4;0
OK;BYE
EXPECTED

check_client C "$3" <<'EXPECTED'
OK;HELLO
OK;ADDED;I4
OK;VOTED;I3;2
OK;VOTED;I4;1
ERR;DUPLICATE
OK;BYE
EXPECTED

diff -u --label 'expected ranking' --label 'actual ranking' - "$4" <<'EXPECTED'
rank,idea_id,author,votes,top3,text
1,I3,B,3,yes,"Чернетки"
2,I4,C,2,yes,"Нагадування"
3,I1,A,1,yes,"Темна тема"
4,I2,B,1,no,"Пошук ідей"
EXPECTED

printf 'T2: responses, phase events and ranking match\n'
