// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

// Scope this cache to one uninterrupted recording of a plan. The first
// dispatch establishes every slot (including null slots) unconditionally.
// Dispatch retains binding state and prepares all bound images every time.
template<class Texture, std::size_t N>
class KfgPlanBindings {
    std::array<Texture*, N> textures{};
    uint32_t nearestMask = 0;
    bool initialized = false;
public:
    template<class Cmd, class Resolve>
    void bind(Cmd *cmd, uint32_t nearest, Resolve resolve) {
        for (std::size_t i = 0; i < N; ++i) {
            Texture *tex = resolve(i);
            if (!initialized || textures[i] != tex) {
                cmd->bindTexture(i, tex);
                textures[i] = tex;
            }
            if (!initialized) {
                cmd->setTextureSrgb(i, true);
                cmd->setSamplerUnnormalized(i, false);
            }
            if (!initialized || ((nearestMask ^ nearest) & (1u << i)))
                cmd->setSamplerNearest(i, (nearest >> i) & 1u);
        }
        nearestMask = nearest;
        initialized = true;
    }
};
