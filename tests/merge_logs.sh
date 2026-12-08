#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

if (( $# == 0 )); then
    printf 'Usage: bash %s JOURNAL.csv [JOURNAL.csv...] > merged.csv\n' "$0" >&2
    exit 2
fi

files=()
for path in "$@"; do
    if [[ ! -r $path || ! -s $path || ! -f $path ]]; then
        printf 'merge_logs: missing or empty journal %s\n' "$path" >&2
        exit 2
    fi
    # Ім'я з = або - має залишатися шляхом, а не параметром awk.
    if [[ $path == /* ]]; then files+=("$path"); else files+=("./$path"); fi
done

header=time_iso,mono_ms,pid,role,client_id,ref,op,result
records=$(mktemp)
trap 'rm -f -- "$records"' EXIT

# Нуль розділяє записи, щоб перенесення рядка всередині CSV-поля лишилося частиною запису.
awk -v header="$header" '
function invalid() {
    printf "merge_logs: invalid CSV at %s:%d\n", FILENAME, FNR > "/dev/stderr"
    valid = 0
    exit 1
}
BEGIN { valid = 1 }
FNR == 1 {
    if (quoted || $0 != header) invalid()
    next
}
{
    if (quoted) record = record "\n" $0
    else record = $0
    for (i = 1; i <= length($0); ++i) {
        if (substr($0, i, 1) == "\"") quoted = !quoted
    }
    if (!quoted) {
        split(record, fields, ",")
        if (fields[2] !~ /^[0-9]+([.][0-9]+)?$/) invalid()
        printf "%s\t%s%c", fields[2], record, 0
    }
}
END { if (valid && quoted) invalid() }
' "${files[@]}" > "$records"

printf '%s\n' "$header"
sort -z -s -t $'\t' -k1,1n "$records" | cut -z -f2- | tr '\000' '\n'
