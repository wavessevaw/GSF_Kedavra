#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the FIFO admission predicate straight from Gamescope's patch."""
import os
from pathlib import Path
import subprocess
import tempfile


def test_latch():
    patch = (Path(__file__).resolve().parents[1] / "gamescope/hooks.patch").read_text()
    added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+"))
    pos = added.index("static uint64_t s_ulKfgEpoch")
    code = added[pos:added.index("\n}", pos) + 2]
    fields = [line for line in added.splitlines() if line.strip().startswith("uint64_t kfg_latch_")]
    assert len(fields) == 2
    for field in ("vblank = vblank_idx", "epoch = s_ulKfgEpoch"):
        assert added.count("entry_win->kfg_latch_" + field + ";") == 2  # XDG and Xwayland
    head = "#include <cassert>\n#include <cstdint>\n#include <initializer_list>\n"
    head += "struct steamcompmgr_win_t {\n" + "\n".join(fields) + "\n};\n"
    main = r"""
int main() {
    for (unsigned hz : {60u, 80u, 90u}) {
        steamcompmgr_win_t a{}, b{};
        const auto cap = hz / 2;
        assert(!kfg_latch_wait(&a, 0, cap, hz));
        // New frame arrives a tick late, then a short one catches up.
        // Old floor grid allowed 0,2,5,6,8,10. Hold the early FIFO only.
        const int offered[]  = {0,2,5,6,8,10,14,16,19,21};
        const int expected[] = {0,2,5,7,9,11,14,16,19,21};
        for (int i=0; i<10; ++i) {
            int t = offered[i];
            if (kfg_latch_wait(&a,t,cap,hz)) ++t;
            assert(t == expected[i] && !kfg_latch_wait(&a,t,cap,hz));
            a.kfg_latch_vblank = t;
            a.kfg_latch_epoch = s_ulKfgEpoch;
            assert(kfg_latch_wait(&a,t,cap,hz));
            assert(!kfg_latch_wait(&b,t,cap,hz));
            assert(!kfg_latch_wait(&a,t+2,cap,hz));
        }
        assert(!kfg_latch_wait(&a,0,cap,hz)); // restarted vblank clock
        assert(kfg_latch_wait(&a,22,cap,hz));
        ++s_ulKfgEpoch;
        assert(!kfg_latch_wait(&a,22,cap,hz));
        // Preserve the fractional cap law for every non-half ratio.
        a.kfg_latch_epoch = s_ulKfgEpoch;
        for (unsigned target=20; target<hz; ++target) {
            if (target == cap) continue;
            for (unsigned last=0; last<hz; ++last) {
                a.kfg_latch_vblank = last;
                for (unsigned t=last; t<=last+5; ++t)
                    assert(kfg_latch_wait(&a,t,target,hz) == (t*target/hz == last*target/hz));
            }
        }
    }
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        binary = Path(tmp) / "latch"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
                        "-Werror", "-x", "c++", "-", "-o", binary],
                       input=head + code + main, text=True, check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    test_latch()
    print("FIFO latch checks passed")
