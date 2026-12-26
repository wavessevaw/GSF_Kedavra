// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Consecutive KMS presentation endpoints. Count a long gap, even if
// it straddles the boundary between two one-second telemetry windows.
// Reset on discontinuities instead of inventing a perfect observation.
struct KfgDisplay {
    struct Interval { uint64_t missed; bool regular; };
    uint64_t last=0, refresh=0;
    uint32_t sequence=0;
    Interval observe(uint64_t ns,uint64_t period,uint32_t serial) {
        Interval out{0,false};
        if(last && ns>last && period && refresh==period){
            const auto dt=ns-last;
            const auto ticks=dt/period+uint64_t(dt%period >= (period+1)/2);
            out.missed=ticks>1?ticks-1:0;
            // Sequence wraps naturally. Some KMS devices report zero
            // on every flip. The clock still works on those devices.
            const uint32_t steps=serial-sequence;
            const bool consecutive=steps==1 || (!sequence && !serial);
            out.regular=consecutive && dt>=period-period/4 && dt<=period+period/4;
        }
        last=ns;refresh=period;sequence=serial;
        return out;
    }
};
