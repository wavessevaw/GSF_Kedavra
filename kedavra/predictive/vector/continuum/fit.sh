#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerate only the calibration function. Point argument 1 at the
# interp.1 kedavra folder. The teacher never ships in the live SPIR-V.
set -euo pipefail
L=$(cd "$(dirname "$0")/.." && pwd)
K=$(cd "$L/../.." && pwd)
old=$(realpath "${1:?Pass the interp.1 kedavra directory}")
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
cd "$temp"
export PYTHONPATH=$L:${PYTHONPATH:-} OPENBLAS_NUM_THREADS=1
mkdir teacher visual
bash "$old"/predictive/pair_build.sh "$temp/teacher" >&2
glslangValidator -V -DKFG_TEACHER=1 "$K/shaders/kfg_predict.comp" -o teacher/kfg_warp.spv >&2
spirv-val --target-env vulkan1.3 --scalar-block-layout teacher/kfg_warp.spv
# Different random seed, palette and motion from the validation fixture.
sed 's/gen(71102)/gen(91781)/;s/0x7abde6/0xc4b491/;s/0xffedc3/0xecd9cd/' "$L"/sweep.cpp > trainer.cpp
grep -q 'gen(91781)' trainer.cpp
g++ -std=c++17 -O3 -fopenmp trainer.cpp -l:libcairo.so.2 -o trainer
for a in val90-25 move90-27; do
  n=${a%-*}
  rate=217
  if [[ $n == move90 ]];then rate=-205;fi
  ./trainer "$rate" 44 90 visual/$n.raw visual/$n.alpha
  python3 "$L"/continuum/teacher.py "$a" >&2
  rm -f "teacher/$a.raw" "visual/$n.raw" "visual/$n.alpha"
done
python3 "$L"/continuum/train.py
