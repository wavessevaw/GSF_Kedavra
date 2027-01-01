#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The reference checkout must contain the interp.1 pair clock.
set -euo pipefail
L=$(cd "$(dirname "$0")/.." && pwd)
K=$(cd "$L/../.." && pwd)
original=$(realpath "${1:?interp.1 kedavra folder}")
out=$(realpath -m "${2:?fresh output directory}")
clip=""
if [[ -n ${3:-} ]]; then clip=$(realpath "$3"); fi
mkdir "$out"
cd "$out"
export PYTHONPATH=$L:${PYTHONPATH:-} OMP_NUM_THREADS=${OMP_NUM_THREADS:-2} OPENBLAS_NUM_THREADS=1
unset KFG_REPLAY_PAD KFG_REPLAY_SIGNAL_NS KEEP_SCENE V PAN_SPEED
mkdir visual on off
g++ -std=c++17 -O3 -fopenmp "$L/sweep.cpp" -l:libcairo.so.2 -o sweep
g++ -std=c++17 -O2 -I"$K/gamescope/src/kfg" -I"$K/sched" "$K/sched/test_continuum.cpp" -o clock
./clock >clock.csv
bash "$original/predictive/pair_build.sh" "$out/base"
bash "$K/predictive/pair_build.sh" "$out/final"
for m in on off; do cp final/{kfg_*.spv,trace} "$m/"; done
python3 "$L/pair_sticks.py" | tee sticks.txt
rm visual/sticks90.{raw,alpha}
for key in rush90-25 rush90-27 rush90-30 rush90-20 snap90-25 rush60-25 rush60-30 mix90-surge mix90-27; do
    n=${key%-*}
    if [[ ! -s visual/$n.raw ]]; then
        case "$n" in rush60)rate=160;; snap90)rate=360;; mix90)rate=-180;; *)rate=240;;esac
        num=64; if [[ $n == rush60 ]];then num=45;fi
        ./sweep "$rate" "$num" "${n: -2}" "visual/$n.raw" "visual/$n.alpha"
    fi
    for m in base final; do
        python3 "$L/replay102.py" . "$m" "$key"
        python3 -c 'from metrics import *; stats(*sys.argv[1:])' "$m" "$key"
        if [[ $key != mix90-27 ]];then rm "$m/$key.raw";fi
    done
done
if [[ -n "$clip" ]]; then
    ffmpeg -v error -i "$clip" -vf "select='eq(n,67)'" -frames:v 1 still.png
    python3 "$L/treeline.py" render still.png visual/pine90.raw
    for m in base final;do
        for key in pine90-25 pine90-27 pine90-30;do
            python3 "$L/replay102.py" . "$m" "$key"
            python3 "$L/treeline.py" "$m" "$key" | tee "$m/$key.scores"
            rm "$m/$key.raw"
        done
    done
fi
python3 "$L/occlusion.py" base final | tee rifle.log
for r in 27 30 25; do
    if [[ $r == 25 ]];then export KEEP_SCENE=1;fi
    python3 "$L/continuum/fractional.py" "$r" base final | tee "clock-$r.txt"
done
python3 "$L/continuum/direct.py" final > direct.csv
python3 "$L/continuum/film.py" Eclipse-Continuum-AB.mp4
python3 "$L/pair_audit.py" base/*.log final/*.log on/*.log off/*.log | tee audit.csv
python3 "$L/continuum/report.py" >scores.csv
