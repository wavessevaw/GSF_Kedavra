// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kfg_forecast.hpp"

// Interpolation-only display clock. All times are display slots.
// A solve belongs to the later REAL source. The ordered queue may still
// consume A/B when C arrives. C's solve runs only after that composite.
struct KfgPairClock {
    using F=KfgForecast;
    struct Point { uint64_t id=0; int64_t tick=0; };
    struct Draw {
        Point left{},right{};
        int64_t tick=-1;
        bool analyze=false, immediate=false;
        float subphase=0; // Continuum, inside a verified real pair only
        bool generated() const {
            return left.id && right.id && left.tick<tick &&
                (tick<right.tick || (subphase>0 && subphase<1 && tick==right.tick));
        }
        float phase() const {
            if(subphase>0)return subphase;
            return generated()?float(tick-left.tick)/float(right.tick-left.tick):0.f;
        }
    };
    Point older{},latest{};
    int64_t lastShown=-1, witnessEnd=-1;
    unsigned shortRun=0;
    // A single missed deadline is not a new game cadence. Two 5-slot
    // intervals in twelve arrivals cover 20..22 FPS at 90 Hz, while a
    // regular 25..30 source never pays for a fourth slot of look-behind.
    static constexpr unsigned window=12;
    unsigned sinceFive=window;
    bool assisted=false, fallback=false;

    // A witness equal to B is an early real endpoint, never a generated
    // picture. Suppress every remaining phase of *that* interval only.
    void reachedEnd(){lastShown=std::max(lastShown,witnessEnd);}
    Draw plan(F &f,int64_t slot,uint64_t source,unsigned hz,bool arrival,
              bool adjacent,const F::Pair &p){
        Draw draw{};
        assisted=fallback=false;witnessEnd=-1;
        if(!source || slot<0 || (!arrival && source!=latest.id) ||
           (!arrival && slot<=f.last))return draw;
        const Point a=older,b=latest;
        auto native=[&](Point q){
            if(q.tick>lastShown){
                draw.right=q; draw.tick=lastShown=q.tick;
            }
            return draw;
        };
        bool lcd=hz<=60;
        auto span=slot-b.tick;
        const bool fresh=slot>f.last;
        f.last=slot;
        const bool reset=arrival && (!b.id || !adjacent || source<=b.id ||
                    !fresh || span<2 || span>5 || f.cooldown);
        if(arrival){
            latest={source,slot};
            older=reset?Point{}:b;
            f.id=source;f.anchor=slot;f.span=reset?0:unsigned(span);
            f.lateSeen=false;
            if(reset){
                if(f.cooldown){--f.cooldown;++f.skipped;}
                // New epoch. The next interval has no previous motion seed.
                f.delay=0;shortRun=0;sinceFive=window;f.motion.fixed=0;
                lastShown=slot-1;
                return native(latest);
            }
            draw.analyze=true;
            shortRun=span==2?std::min(16u,shortRun+1):0;
            if(!f.delay)f.delay=(!lcd && span>=3)?3:2;
            if(!lcd){
                const bool deep=span==5 && sinceFive<window-1;
                sinceFive=span==5?0:std::min(window,sinceFive+1);
                // At a two-tick arrival a four-tick look-behind would
                // still need the old solve on the following paint. Shorten
                // now so the new solve can safely reclaim its scratch.
                if(span==2)sinceFive=window;
                if(span>=4 && f.delay<3)f.delay=3;
                if(deep)f.delay=4;
                if(f.delay==4 && sinceFive==window)f.delay=3;
            }
            // Do not jump the clock back and forth during an active pan.
            if(lcd || (shortRun>=8 && p.ready() && (p.quiet || p.cut)))f.delay=2;
        }
        if(!latest.id || !older.id || !f.delay)return draw;
        const bool moving=p.ready() && !p.cut && !p.quiet &&
            (p.turn || p.radial() || p.x*p.x+p.y*p.y>=4.f);
        if(moving && !f.motion.fixed)++f.locks;
        if(p.ready())f.motion.fixed=moving?f.delay:0;
        const int64_t target=slot-f.delay;
        if(target<=lastShown)return draw;
        if(target>=latest.tick)return native(latest);
        if(target==older.tick)return native(older);

        Point l=older,r=latest;
        if(target<older.tick){
            // delay <= current span + 1. Only the arrival itself can
            // still need the old pair, and all three colours are resident.
            if(!arrival || !a.id || a.tick>=target)return draw;
            l=a;r=b;
        }
        const bool current=arrival && r.id==latest.id;
        if(f.cooldown){fallback=true;return draw;}
        if(!current){
            const bool ordered=p.valid && p.mapped && p.seq>p.completed &&
                               !f.slow && !f.slowWarp && !f.misses;
            if(!ordered && !f.usable(p)){fallback=true;return draw;}
            if(ordered)++f.queued;
        }
        draw.left=l;draw.right=r;draw.tick=target;draw.immediate=current;
        lastShown=target;witnessEnd=r.tick;
        if(current)++f.bridges;else ++f.settles;
        return draw;
    }
};
