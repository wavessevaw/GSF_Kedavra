// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gamescope/src/kfg/kfg_analysis_timing.hpp"
#include <cassert>
int main() {
    KfgAnalysisWindow w;
    int passes = 2, attempts = 0;
    bool available = true;
    uint64_t time = 20;
    auto now = [&] { return time; };
    auto submit = [&] {
        ++attempts;
        if (!available || !passes) return false;
        --passes;
        return true;
    };
    w.beforeWait(false, submit, now);
    assert(attempts == 0);
    w.beforeWait(true, submit, now);
    w.beforeWait(true, submit, now);
    assert(passes == 1 && attempts == 1);
    time += 75;
    w.afterPresent(submit, now);
    assert(passes == 1 && w.early == 1 && w.elapsedNs == 75 && !w.issued);
    // Failed command allocation before the wait. Retry at the original point.
    available = false;
    w.beforeWait(true, submit, now);
    available = true;
    w.afterPresent(submit, now);
    assert(passes == 0 && w.fallback == 1 && w.early == 1);
    // Alternate backend, immediate completion, or failed commit.
    passes = 2;
    w.afterPresent(submit, now);
    assert(passes == 1 && w.fallback == 2);
    w.beforeWait(true, submit, now);
    w.afterPresent(submit, now);
    w.afterPresent(submit, now);
    assert(passes == 0 && w.early == 2 && w.fallback == 2 && w.elapsedNs == 75);
}
