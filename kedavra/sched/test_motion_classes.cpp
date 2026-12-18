// SPDX-License-Identifier: GPL-3.0-or-later
// Independent finite-score property test of kfg_select's equivalence classes.
// Equal vector IDs have exactly the same raw window and consistency term.
#include <cassert>
#include <array>
#include <random>
#include <cstdint>
#include <cstdio>

int main() {
    std::mt19937 rng(412);
    for (unsigned sample = 0; sample < 250000; ++sample) {
        std::array<unsigned,12> v{}, dist{};
        std::array<float,12> raw{}, score{};
        const unsigned classes = 1 + rng()%12;
        for (int j = 0; j < 12; ++j) {
            v[j] = j ? rng()%classes : 0;
            raw[j] = float(rng()%16)*0.001f;
            score[j] = raw[j] + float(rng()%11)*0.003f;
            dist[j] = rng()%80;
        }
        dist[v[1]] = 0;
        auto price = [&](int slot) {
            return score[v[slot]] + (!slot ? -0.004f : slot == 9 ? 0.002f :
                         slot >= 10 ? 0.015f : 0.0005f * dist[v[slot]]);
        };
        int expected = 0;
        for (int j = 1; j < 12; ++j)
            if (price(j) < price(expected)) expected = j;
        unsigned active = 0;
        for (int j = 1; j < 12; ++j)
            if (v[j]) active |= 1u << j;
        int winner = 0;
        const int border = 3 + rng()%4;
        float borderScore = score[0];
        while (active && price(winner) > 0) {
            int i = __builtin_ctz(active), slot = i;
            unsigned group = 0;
            for (int j = 1; j < 12; ++j)
                if (v[i] == v[j]) group |= 1u << j;
            active &= ~group;
            if (v[i] == v[border]) borderScore = score[v[i]];
            if ((group & 512u) && score[v[i]] + 0.002f < price(slot)) slot = 9;
            if ((group & 3072u) && score[v[i]] + 0.015f < price(slot))
                slot = (group & 1024u) ? 10 : 11;
            if (price(slot) < price(winner) || (price(slot)==price(winner) && slot<winner))
                winner = slot;
        }
        assert(winner == expected);
        if (price(winner) > 0.03f) assert(borderScore == score[v[border]]);
    }
    puts("250000 groups and original tie order OK");
}
