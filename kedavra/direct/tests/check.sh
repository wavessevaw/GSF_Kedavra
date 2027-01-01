#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run only under an isolated account, or select an otherwise unused SteamAppId.
# Optional second argument is the prior kedavra tree.
set -euo pipefail
out=$(realpath -m "$1")
here=$(cd "$(dirname "$0")"/../.. && pwd)
old=""
if [[ -n ${2:-} ]]; then old=$(realpath "$2"); fi
mkdir -p "$out"
cd "$here"
bash direct/build.sh "$out/layer"
bash predictive/pair_build.sh "$out/final"
g++ -std=c++17 -O2 direct/tests/transport.cpp -o "$out/transport"
g++ -std=c++17 -O2 direct/tests/capture.cpp -o "$out/capture" ${LDFLAGS:-} -lvulkan
gcc -std=c11 -O2 -DKFG_TEST_VARIANTS -Iengine direct/tests/replay.c engine/kfg_vk.c ${LDFLAGS:-} -lm -lvulkan -o "$out/replay"
g++ -std=c++17 -O3 -fopenmp predictive/vector/sweep.cpp -l:libcairo.so.2 -o "$out/sweep"
cd "$out"
./transport
for i in 1 4 5 0 2 6 7 3; do
    rate=165
    if ((i==0 || i==2)); then rate=-195; fi
    SteamAppId=9876543 timeout 25 sh layer/run ./capture "$i" "$rate" "mode$i.bin"
    if ((i==3)); then continue; fi
    mv=0
    if ((i==4 || i==5)); then mv=$i; fi
    ./replay final "mode$i.bin" "mode$i.rgba" "$mv" >"mode$i.csv" 2>"mode$i.log"
    tail -2 "mode$i.log"
    cat "mode$i.csv"
    if ((i==6 || i==7 || i==5)); then cmp mode1.rgba "mode$i.rgba"; fi
    if ((i==2)); then cmp mode0.rgba mode2.rgba; fi
    if ((i!=1 && i!=4 && i!=0)); then rm "mode$i.bin" "mode$i.rgba"; fi
done
if [[ -n $old ]]; then
    bash "$old/predictive/pair_build.sh" "$out/base"
    python3 "$here/direct/tests/foliage.py" "$out" "$out/base"
else
    python3 "$here/direct/tests/foliage.py" "$out" - quick
fi
