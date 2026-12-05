// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <vector>
struct KfgNativeCadence {
    uint32_t app = 0;
    uint64_t commit = 0, lastNs = 0;
    bool observe(uint32_t nextApp, uint64_t nextCommit, uint64_t now, bool menu,
                 std::vector<double>& intervals) {
        if (menu || !nextApp) {
            app = 0;
            commit = lastNs = 0;
            intervals.clear();
            return false;
        }
        if (app != nextApp) {
            app = nextApp;
            commit = lastNs = 0;
            intervals.clear();
        }
        if (!nextCommit || nextCommit == commit) return false;
        if (lastNs && now > lastNs && intervals.size() < 512)
            intervals.push_back(double(now - lastNs) / 1e6);
        commit = nextCommit;
        lastNs = now;
        return true;
    }
};
