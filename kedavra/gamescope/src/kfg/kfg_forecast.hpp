// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include "kfg_sched.h"

// At most one real endpoint is pending. Reconstruct the time between two
// commits on arrival; extrapolate only when a display slot lacks a new commit.
// Anchors are display slots rather than paints. No CPU wait and no FIFO drain.
struct KfgForecast {
    enum class Phase { Native, Carry, Bridge, Settle, Project, Repeat };
    struct Pair {
        bool valid=false;
        uint64_t seq=0, completed=0;
        bool mapped=false, cut=false, quiet=false;
        bool ready() const { return valid && seq && seq<=completed && mapped; }
    };
    struct Step {
        Phase phase;
        unsigned num=0,den=1;
        float ratio=1.f;
        bool analyze=false;
        bool generated() const {
            return phase==Phase::Bridge || phase==Phase::Settle || phase==Phase::Project;
        }
    };
    uint64_t id=0;
    int64_t anchor=0, last=-1;
    unsigned span=0,delay=0,misses=0,slow=0,slowWarp=0,cooldown=0;
    bool due=false,lateSeen=false;
    uint64_t late=0,skipped=0,quiet=0,refused=0,throttles=0;
    uint64_t bridges=0,settles=0,projects=0,duplicates=0,expired=0,queued=0;
    void reset() {
        id=0; span=delay=misses=slow=slowWarp=cooldown=0;
        anchor=0;last=-1;due=lateSeen=false;
    }
    void pressure(unsigned &streak) {
        if(++streak>=3){
            cooldown=4; ++throttles; misses=slow=slowWarp=0;
        }
    }
    void sample(double us,uint64_t periodNs) {
        if(periodNs && us>0.75*(double(periodNs)/1000.0))pressure(slow);
        else slow=0;
    }
    void warpSample(double us,uint64_t periodNs) {
        if(periodNs && us>0.35*(double(periodNs)/1000.0))pressure(slowWarp);
        else slowWarp=0;
    }
    bool usable(const Pair &pair) {
        if(!pair.valid)return false;
        if(!pair.ready()){
            if(!lateSeen){pressure(misses);lateSeen=true;}
            ++late;return false;
        }
        misses=0;
        if(pair.cut){++refused;return false;}
        if(pair.quiet){++quiet;return false;}
        return true;
    }
    Step arrive(uint64_t source,int64_t slot,unsigned cap,unsigned hz,bool adjacent,
                const Pair &prior) {
        unsigned before=span;
        bool pending=due;
        span=(id && source>id && adjacent && slot>anchor && slot-anchor<=5)?
            unsigned(slot-anchor):0;
        last=anchor=slot;id=source;due=false;
        // A 30 Hz source at 90 Hz has two intervening display ticks. At
        // fractional 35/40 Hz reserve just one, even across a longer interval.
        delay=cap && hz>=3*cap && hz>=85 ? 2u : 1u;
        if(span>0)delay=std::min(delay,span-1);
        bool paired=span!=0;
        if(cooldown){--cooldown;++skipped;paired=false;}
        Step s{Phase::Native,0,1,1.f,paired};
        // An early source may arrive on the exact tick owed to the pending
        // real image. Retire that image now and keep just the latest one.
        if(pending && paired && span<=2){
            delay=span;
            due=true;
            lateSeen=false;
            return {Phase::Carry,0,1,1.f,true};
        }
        if(pending)++expired;
        if(!pending && paired && delay && before && usable(prior) && !cooldown) {
            due=true;
            s.phase=Phase::Bridge;
            s.num=span-delay;s.den=span;
            s.ratio=std::clamp(float(span)/float(before),.5f,2.f);
            ++bridges;
        }
        lateSeen=false;
        return s;
    }
    Step held(uint64_t current,int64_t slot,unsigned cap,unsigned hz,const Pair &pair){
        Step repeat{Phase::Repeat};
        if(!id || id!=current || slot<=last || slot<=anchor)return repeat;
        last=slot;
        int64_t age=slot-anchor;
        if(due) {
            // The final in-pair correction has two real endpoints. Its
            // producer is already ahead of the composite on this same
            // queue, with a history barrier. Let the GPU test cut/quiet
            // there. Never read unfinished host data or predict this way.
            const bool ordered=pair.valid && pair.mapped && pair.seq>pair.completed &&
                               !cooldown && !slow && !slowWarp;
            if(age<delay && (ordered || usable(pair))){
                if(ordered)++queued;
                ++settles;
                return {Phase::Settle,unsigned(span-delay+age),span};
            }
            due=false;
            return {Phase::Native};
        }
        // Do not advance to the next source time speculatively. A missed
        // input can fill additional display slots, never initiate a chain.
        if(!span || cooldown || age<=delay || age>5 || !cap || !hz)return repeat;
        unsigned elapsed=unsigned(age)-delay;
        const unsigned nominal=(hz+cap-1)/cap;
        if(elapsed>2 || (unsigned(age)>nominal && delay<2))return repeat;
        // By now we know this interval is at least age+1 ticks. At
        // 35 and 40 Hz this resolves the 2/3 ambiguity without a guess.
        unsigned ticks=std::max(unsigned(age+1),nominal);
        if(3*elapsed>2*ticks || !usable(pair))return repeat;
        ++projects;
        return {Phase::Project,elapsed,ticks};
    }
};
