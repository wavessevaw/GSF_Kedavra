#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
dest=$(realpath -m "$1")
clock=${2:-gamescope/src/kfg}
mkdir -p "$dest"
control=()
if [[ ${3:-} == p4 ]]; then control=(-DKFG_P4_CONTROL); fi
c++ "${control[@]}" -O2 -std=c++17 -I"$clock" -Isched -c predictive/trace_clock.cpp -o "$dest/clock.o"
cc -DKFG_TEST_VARIANTS -std=c11 -O2 -Iengine predictive/trace.c engine/kfg_vk.c "$dest/clock.o" ${LDFLAGS:-} -lm -lvulkan -lstdc++ -o "$dest/trace"
