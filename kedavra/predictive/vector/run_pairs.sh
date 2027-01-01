#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Usage: bash run_pairs.sh ORIGINAL_KEDAVRA NEW_OUTPUT_DIR [IMG_4073.mov]
set -euo pipefail
L=$(cd "$(dirname "$0")" && pwd)
K=$(cd "$L/../.." && pwd)
original=$(realpath "$1")
out=$(realpath -m "$2")
clip=""
if [[ -n ${3:-} ]]; then clip=$(realpath "$3"); fi
mkdir "$out"
cd "$out"
export PYTHONPATH=$L KFG_REPLAY_SPARE=1 KFG_REPLAY_AXES=1 KFG_REPLAY_ORACLE=1
unset KFG_REPLAY_NO_ORACLE KFG_REPLAY_PAD
mkdir visual on off
g++ -std=c++17 -O3 -fopenmp "$L/sweep.cpp" -l:libcairo.so.2 -o sweep
bash "$original/predictive/compile2.sh" "$out/base"
bash "$original/predictive/trace_build.sh" "$out/base"
bash "$K/predictive/pair_build.sh" "$out/final"
for m in on off; do cp final/{kfg_*.spv,trace} "$m/"; done
python3 "$L/pair_sticks.py" | tee sticks.log
rm visual/sticks90.{raw,alpha}
./sweep 240 64 90 visual/rush90.raw visual/rush90.alpha
python3 "$L/occlusion.py" base final | tee rifle.log
rm base/rifle90-25.raw final/rifle90-25.raw visual/rifle90.{raw,alpha}
keys=(rush90-25 rush90-27 rush90-30 rush90-20 rush90-45 rush90-surge rush60-30 rush80-27 mix90-27 snap90-25)
if [[ -n "$clip" ]]; then
    ffmpeg -v error -i "$clip" -vf "select='eq(n,67)'" -frames:v 1 still.png
    python3 "$L/treeline.py" render still.png visual/pine90.raw
    keys+=(pine90-25 pine90-30)
fi
for k in "${keys[@]}"; do
    n=${k%-*}
    if [[ ! -s visual/$n.raw ]]; then
        case "$n" in rush60)rate=160;; snap90)rate=360;; mix90)rate=-180;; *)rate=240;;esac
        ./sweep "$rate" 64 "${n: -2}" "visual/$n.raw" "visual/$n.alpha"
    fi
    for m in base final; do
        python3 "$L/replay102.py" . "$m" "$k"
        if [[ $n == pine* ]]; then python3 "$L/treeline.py" "$m" "$k";fi
        python3 -c 'from metrics import *; print(*sys.argv[1:],*np.round(summary(stats(*sys.argv[1:])),4))' "$m" "$k"
    done
    python3 "$L/pair_film.py" "$k"
    rm "base/$k.raw" "final/$k.raw"
done
python3 "$L/pair_audit.py" final/*.log on/*.log off/*.log | tee audit.csv
python3 "$L/pair_scores.py" base final >scores.csv
