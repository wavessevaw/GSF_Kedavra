// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Delayed timestamp results from one overload share a single cooldown.
// Each successful sample after resuming earns back one level of retry delay.
struct KfgSrBudget {
    uint64_t untilNs = 0;
    unsigned trips = 0;

    void sample(uint64_t now, bool over) {
        if (now < untilNs)
            return;
        if (over) {
            if (trips < 4)
                ++trips;
            untilNs = now + (uint64_t{2000000000} << trips);
        } else if (trips) {
            --trips;
        }
    }
};
