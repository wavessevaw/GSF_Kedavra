// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <optional>

// A query can be missing if all slots are occupied, a new frame interrupted
// the old analysis, or the plan contained only the initial luma pyramid.
struct KfgAnalysisTiming {
    uint64_t serial = 0;
    double firstUs = 0;
    bool valid = false;
    std::optional<double> sample(uint64_t id,bool first,bool last,bool pair,double us) {
        if (!pair) {
            valid=false;
            return {};
        }
        if(first) {
            valid=!last;
            serial=id;
            firstUs=us;
            if(last) return us;
            return {};
        }
        if(!last || !valid || serial!=id) {
            valid=false;
            return {};
        }
        valid=false;
        return firstUs+us;
    }
};

// Owned by the compositor thread, never the DRM event thread. Keep the
// two-part plan split across paints even if Present retries its commit.
// A failed allocation has not advanced the plan and may be retried.
struct KfgAnalysisWindow {
    bool issued = false;
    uint64_t submittedNs = 0, early = 0, fallback = 0, elapsedNs = 0;

    template<class Submit, class Clock>
    void beforeWait(bool applied, Submit submit, Clock now) {
        if (!applied || issued || !submit()) return;
        issued = true;
        submittedNs = now();
        ++early;
    }
    template<class Submit, class Clock>
    void afterPresent(Submit submit, Clock now) {
        if (issued) {
            const uint64_t end = now();
            if (end > submittedNs) elapsedNs += end - submittedNs;
        } else if (submit()) {
            ++fallback;
        }
        issued = false;
    }
};
