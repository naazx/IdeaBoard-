#!/usr/bin/env bash
set -euo pipefail

if (( $# > 2 )); then
    printf 'Usage: bash %s [port] [build-dir]\n' "$0" >&2
    exit 2
fi

tests=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
failed=()
for number in 1 2 3 4 5 6; do
    printf '\nRunning T%s\n' "$number"
    if ! bash "$tests/t$number.sh" "$@"; then
        failed+=("T$number")
    fi
done

if (( ${#failed[@]} != 0 )); then
    printf '\nFailed: %s\n' "${failed[*]}" >&2
    exit 1
fi
printf '\nT1–T6 passed\n'
