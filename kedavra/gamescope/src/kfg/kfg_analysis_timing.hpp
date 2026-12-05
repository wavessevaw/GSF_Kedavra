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
