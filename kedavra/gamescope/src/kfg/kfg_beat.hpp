// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Count *target* vblanks in the same time domain as the FIFO limiter.
// A change of CPU wake margin is not a change of scene velocity.
struct KfgBeat {
    uint64_t target=0,period=0;
    int64_t slot=-1;
    uint64_t gaps=0,repaints=0,lateSolvesAvoided=0;

    // Steam UI and disabled FG do not represent missed game flips.
    // Keep diagnostic totals and the monotonic serial across a pause.
    void suspend(){period=0;}
    static bool changed(uint64_t a,uint64_t b){
        return !a || !b || (a>b?a-b:b-a)>a/2000;
    }
    int64_t observe(uint64_t next,uint64_t refresh){
        if(!refresh)return slot;
        if(changed(period,refresh)){
            target=next;
            period=refresh;
            return ++slot;
        }
        // Never allow a late paint of an old frame to move the epoch.
        if(next<=target){++repaints;return slot;}
        const uint64_t dt=next-target;
        const uint64_t count=dt/period+uint64_t(dt%period>=(period+1)/2);
        if(!count){++repaints;return slot;}
        gaps+=count-1;
        target=next;
        slot+=int64_t(count);
        return slot;
    }
    // A speculative full solve is optional. Its last combined timestamp
    // must not be added to the analysis duration a second time.
    bool fits(uint64_t now,double aUs,double wUs,bool combined) const {
        if(target<=now || !period || aUs<=0 || wUs<=0)return false;
        const double workNs=1000.*(combined?wUs:aUs+wUs);
        // Reserve one twentieth of a refresh for the remaining composite.
        return workNs+double(period)/20.<double(target-now);
    }
};
