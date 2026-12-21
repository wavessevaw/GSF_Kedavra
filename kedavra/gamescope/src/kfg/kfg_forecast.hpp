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
        bool mapped=false, cut=false, quiet=false, turn=false;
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
    unsigned sustained=0,span=0,delay=0,misses=0,slow=0,slowWarp=0,cooldown=0;
    bool due=false,lateSeen=false,primed=false;
    // A one-slot increase in delay must not reconstruct the projection
    // we just displayed. Spread it over Bridge, Settle and the real frame.
    bool entering=false;
    int64_t projected=-1;
    uint64_t late=0,skipped=0,quiet=0,refused=0,throttles=0;
    uint64_t bridges=0,settles=0,projects=0,duplicates=0,expired=0,queued=0;
    // A real pair longer than 1/30 s, or a held slot which proves
    // such an interval is already in progress. Do not infer input rate
    // from the requested game cap or from the generated output count.
    bool longPair(const Step &s, unsigned hz) const {
        return hz && (30u*span>hz || (s.phase==Phase::Project &&
               last>=anchor && 30*(last-anchor+1)>hz));
    }
    void reset() {
        id=0; sustained=span=delay=misses=slow=slowWarp=cooldown=0;
        projected=-1;entering=false;
        anchor=0;last=-1;due=lateSeen=primed=false;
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
        unsigned before=span,previousDelay=delay;
        bool justProjected=slot>0 && projected==slot-1;
        projected=-1;
        entering=false;
        bool pending=due;
        span=(id && source>id && adjacent && slot>anchor && slot-anchor<=5)?
            unsigned(slot-anchor):0;
        last=anchor=slot;id=source;due=false;
        // A fractional cap alternates short and long source intervals.
        // On the OLED, budget for the long interval to avoid extrapolating
        // just before a timely stop. A short interval can retire the old
        // native on arrival and continue inside the new pair next tick.
        delay=cap && hz>=85 ? std::clamp((hz+cap-1)/cap,2u,4u)-1u : 1u;
        // A 45 Hz ceiling does not imply 45 distinct sources per second.
        // On three consecutive slow intervals, spend one display slot on
        // a second in-pair sample rather than a second blind prediction.
        // Return to one slot as soon as the game delivers a two-slot pair.
        sustained=(hz>=85 && cap*2>=hz && span>=3)?std::min(sustained+1,3u):0u;
        if(sustained==3)delay=2;
        if(span>0)delay=span==1?0u:std::min(delay,span);
        else primed=false;
        bool paired=span!=0;
        if(cooldown){--cooldown;++skipped;paired=false;}
        Step s{Phase::Native,0,1,1.f,paired};
        // An early source may arrive on the exact tick owed to the pending
        // real image. Retire that image now and keep just the latest one.
        if(pending && paired && (span<=2 || span<=delay)){
            delay=std::min(delay,span);
            if(!delay)delay=1;
            due=true;
            lateSeen=false;
            return {Phase::Carry,0,1,1.f,true};
        }
        if(pending)++expired;
        if(!pending && paired && delay && before && usable(prior) && !cooldown) {
            due=true;
            if(primed && span==delay)--delay;
            primed=true;
            // Prime the whole interval only once. A phase of zero is the
            // endpoint already on screen, never a new generated frame.
            if(span==delay){
                lateSeen=false;
                return {Phase::Repeat,0,1,1.f,true};
            }
            s.phase=Phase::Bridge;
            // The previous forecast already reached slot-2. At the
            // old phase the new pair would show that instant again.
            // Advance 2/3, 2/3, 2/3 of a slot to reach the new real
            // endpoint on its original deadline. No source is queued.
            entering=hz>=85 && cap*2>=hz && previousDelay==1 && delay==2 &&
                     justProjected && span>=3;
            s.num=span-delay;s.den=span;
            if(entering){s.num=3*s.num+2;s.den*=3;}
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
                unsigned n=unsigned(span-delay+age);
                if(entering)return {Phase::Settle,3*n+1,3*span};
                return {Phase::Settle,n,span};
            }
            due=false;
            return {Phase::Native};
        }
        // Do not advance to the next source time speculatively. A missed
        // input can fill additional display slots, never initiate a chain.
        if(!span || cooldown || age<=delay || age>5 || !cap || !hz)return repeat;
        unsigned elapsed=unsigned(age)-delay;
        const unsigned nominal=(hz+cap-1)/cap;
        // With a 45 fps target and confirmed 3–5 slot camera turns, a
        // second short projection replaces one freeze. Only use the
        // completed fit, never an unfinished pair or an overloaded GPU.
        const bool slowSource=hz>=85 && nominal==2 && delay==1 && span>=3 &&
                              pair.turn && pair.ready() && !slow && !slowWarp && !misses;
        if((hz>=85 && unsigned(age)<nominal) || elapsed>2 || (unsigned(age)>nominal && delay<2 && !slowSource))return repeat;
        // An input arriving after the nominal interval must span at
        // least age+1 slots. Only extrapolate the uncovered remainder.
        unsigned ticks=std::max(unsigned(age+1),nominal);
        if(slowSource)ticks=std::max(span,ticks);
        // Flow is a displacement over the LAST measured interval. Using
        // the next possible arrival as its duration makes alternating
        // 4/5-slot pairs speed up and slow down. Limit a second step so
        // it cannot overtake the earliest possible incoming bridge.
        const unsigned measured=(hz>=85 && ((delay==2 && span>=3) ||
            (nominal==2 && delay==1 && span>=2 && elapsed==1)))?
            std::max(span,unsigned(age)):ticks;
        if(3*elapsed>2*ticks || !usable(pair))return repeat;
        // The extra half-pair on a 3→4 miss reaches 1.5 slots,
        // not 2. Only a full step can coincide with the next bridge.
        if(pair.turn && span>=3 && span>=unsigned(age+1) && !slow && !slowWarp)
            projected=slot;
        ++projects;
        // Keep the conservative horizon for unmodelled motion. Only
        // a corroborated camera ray may use this measured horizon.
        return {Phase::Project,elapsed,ticks,float(elapsed)/measured};
    }
};
