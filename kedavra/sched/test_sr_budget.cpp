// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gamescope/src/kfg/kfg_sr_budget.hpp"
#include <cassert>
#include <cstdio>

int main() {
    constexpr uint64_t second = 1000000000;
    KfgSrBudget budget;
    for (unsigned i = 0; i < 4; ++i)
        budget.sample(second + i * 1000000, true);
    assert(budget.trips == 1 && budget.untilNs == 5 * second);
    budget.sample(2 * second, false);  // older query during cooldown
    assert(budget.trips == 1);
    budget.sample(5 * second, true);
    assert(budget.trips == 2 && budget.untilNs == 13 * second);
    budget.sample(13 * second, false);
    budget.sample(14 * second, false);
    assert(budget.trips == 0);
    budget.sample(15 * second, true);
    assert(budget.trips == 1 && budget.untilNs == 19 * second);
    std::puts("PASS: delayed GPU samples, overload on retry, recovery");
}
