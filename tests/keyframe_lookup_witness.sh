#!/usr/bin/env bash
# Copyright (c) 2026 Thomas Edvalson
# SPDX-License-Identifier: MIT
set -euo pipefail

repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT

if [[ "${1:-}" == "--binary" ]]; then
    binary=${2:?Pass the path to the built twink_keyframe_lookup_witness executable.}
else
    build=${1:?Pass --binary <exe> or the path to a strict static build of Twink.}
    binary="$scratch/lookup"
    "${CXX:-c++}" -O2 -std=c++17 -fno-rtti -fno-exceptions -Wall -Wextra -Wpedantic \
        -DTWINK_STRICT_ENFORCED=1 -I"$repo/include" "$repo/tests/keyframe_lookup_witness.cpp" \
        "$build/libtwink_evaluation.a" "$build/libtwink_math.a" -o "$binary"
fi

for size in 1024 131072; do
    valgrind --quiet --tool=callgrind --instr-atstart=no \
        --callgrind-out-file="$scratch/lookup-$size" "$binary" "$size"
done

small=$(awk '/^summary:/ {print $2}' "$scratch/lookup-1024.1")
large=$(awk '/^summary:/ {print $2}' "$scratch/lookup-131072.1")
# A 128x larger track adds seven binary search levels. Leave headroom
# for compiler and build-mode differences while rejecting linear scan growth.
awk -v small="$small" -v large="$large" 'BEGIN {
    if (small <= 0 || large <= 0) exit 1
    printf "Sampled instructions: %d at 1,024 keys, %d at 131,072 keys (%.2fx)\n", small, large, large / small
    if (large > 3 * small) exit 1
}'
