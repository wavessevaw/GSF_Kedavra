#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
dest=$(realpath -m "$1")
cd "$(dirname "$0")/.."
bash predictive/compile2.sh "$dest"
c++ -O2 -std=c++17 -Igamescope/src/kfg -Isched -c predictive/pair_replay.cpp -o "$dest/clock.o"
cc -DKFG_TEST_VARIANTS -std=c11 -O2 -Iengine predictive/pair_replay.c engine/kfg_vk.c "$dest/clock.o" ${LDFLAGS:-} -lm -lvulkan -lstdc++ -o "$dest/trace"
