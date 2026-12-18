// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include "kfg_sched.h"

// Causal clock. Only game commits advance the anchor. A missing phase is
// dropped, never enqueued for later. No generation can delay a real decision.
struct KfgForecast {
    uint64_t id=0;
    int64_t anchor=0, previous=0;
    unsigned span=0, misses=0, slow=0, slowWarp=0, cooldown=0;
    int64_t lastPhase=0;
    bool attempted=false;
    uint64_t late=0, skipped=0, quiet=0, refused=0, throttles=0;
    void reset() {
        id=0; span=misses=slow=slowWarp=cooldown=0; lastPhase=0; anchor=previous=0; attempted=false;
    }
    void pressure(unsigned &streak) {
        if(++streak>=3){
            cooldown=8; ++throttles; misses=slow=slowWarp=0;
        }
    }
    // Called after the real composite for each accepted source. A source
    // without an adjacent predecessor only seeds luma history.
    bool latch(uint64_t source,int64_t slot,bool adjacent) {
        previous=anchor;
        span=(id && source>id && adjacent && slot>previous && slot-previous<=5)?
            unsigned(slot-previous):0;
        anchor=lastPhase=slot; id=source; attempted=false;
        if(cooldown){--cooldown; ++skipped;return false;}
        return span>1;
    }
    // One timing observation per completed analysis. Long submissions can
    // compete with the game even when a phase wasn't requested.
    void sample(double us,uint64_t periodNs) {
        if(periodNs && us>0.75*(double(periodNs)/1000.0))pressure(slow);
        else slow=0;
    }
    void warpSample(double us,uint64_t periodNs) {
        if(periodNs && us>0.35*(double(periodNs)/1000.0))pressure(slowWarp);
        else slowWarp=0;
    }
    kfg_decision choose(int64_t slot,uint64_t current,bool fresh,unsigned mult,
                        bool paired,uint64_t seq,uint64_t completed,bool readable,
                        bool cut,bool stationary) {
        kfg_decision d{};
        d.state=KFG_STATE_ACTIVE;
        d.content=slot; d.pos=slot*KFG_SCHED_SUB;
        d.src_a=current;
        if(fresh){d.show=KFG_SHOW_REAL;return d;}
        d.show=KFG_SHOW_REPEAT;
        d.reason=KFG_REPEAT_CADENCE;
        if(!id || current!=id || !paired || !span || slot<=lastPhase ||
           slot-anchor>=int64_t(mult))return d;
        const auto age=unsigned(slot-anchor);
        // Keep the extrapolation horizon within 2/3 of the last real interval.
        if(3*age>2*span)return d;
        lastPhase=slot;
        if(!seq || seq>completed || !readable){
            if(!attempted){pressure(misses);attempted=true;}
            ++late; d.reason=KFG_REPEAT_ME_LATE; return d;
        }
        if(!attempted)misses=0;
        attempted=true;
        if(cut || stationary){
            if(cut)++refused;else ++quiet;
            return d;
        }
        d.phase_num=age; d.phase_den=span;
        d.show=KFG_SHOW_GEN; d.reason=KFG_REPEAT_NONE;
        return d;
    }
};
