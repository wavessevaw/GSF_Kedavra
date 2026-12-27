// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include "kfg_sched.h"

// At most one real endpoint is pending. Reconstruct the time between two
// commits on arrival; extrapolate only when a display slot lacks a new commit.
// Anchors are display slots rather than paints. No CPU wait and no FIFO drain.
#define KFG_PANEL_CLOCK 1
#define KFG_MOTION_LOCK 1
struct KfgForecast {
    static constexpr bool panel(unsigned hz) {return hz==60 || hz==80 || hz>=85;}
    static constexpr bool tracks(unsigned hz,unsigned cap) {
        return panel(hz) && cap*2==hz;
    }
    // Express the typical shutter in 90 Hz periods so equal angular
    // velocities don't soften LCD frames more just for lasting longer.
    static int shutterTicks(unsigned slots,unsigned hz) {
        return int(hz==60?(slots*3+1)/2:slots);
    }
    enum class Phase { Native, Carry, Bridge, Settle, Project, Repeat };
    struct Pair {
        bool valid=false;
        uint64_t seq=0, completed=0;
        bool mapped=false, cut=false, quiet=false, turn=false;
        bool fast=false;
        float x=0,y=0,lx=0,ly=0;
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
    // Motion Lock. No queue of pictures. Keep a clock for the active turn
    // and a one-interval, out-of-sample test of the camera forecast.
    struct Motion {
        unsigned fixed=0, coast=0, steady=0, loss=0;
        bool verified=false, canPrime=false, starting=false, predicted=false, awaiting=false;
        float vx=0,vy=0,error=0;
        uint64_t issued=0;
        static bool fit(const Pair &p){
            return p.ready() && p.turn && !p.cut && !p.quiet &&
                   p.x*p.x+p.y*p.y>=4 && p.lx*p.lx+p.ly*p.ly>=4;
        }
    } motion;
    uint64_t locks=0, validated=0, rejected=0, safetyTrips=0;
    // Evaluate a velocity only once a different real pair is complete.
    // The slot count is measured, not inferred from the game's cap.
    void checkForecast(const Pair &p){
        auto &m=motion;
        if(!m.awaiting || !p.ready() || p.seq==m.issued || !span)return;
        m.awaiting=false;
        if(p.cut)return;
        float dx=p.x/span-m.vx,dy=p.y/span-m.vy;
        float q=Motion::fit(p) ? (dx*dx+dy*dy)/std::max(1.f,m.vx*m.vx+m.vy*m.vy) : 1.f;
        m.verified=q<.01f;
        ++validated;
        m.error+=.375f*(std::min(q,1.f)-m.error);
        if(q>.09f){ ++rejected; m.loss=4; }
        else if(m.loss)--m.loss;
    }
    void clockTurn(const Pair &p, bool eligible, bool pending, bool justProjected,
                   unsigned previousDelay,unsigned before){
        auto &m=motion;
        if(!eligible || p.cut){m={};return;}
        m.awaiting=m.predicted;
        m.predicted=false;
        const bool supported=Motion::fit(p);
        if(!supported){
            // Carry through a short loss of the fit. Retire an extra tick on
            // quiet/unsupported motion, never on a camera projection.
            if((m.fixed==2 || (previousDelay==2 && m.loss)) && !p.quiet && m.coast<3 && pending && span==2){
                ++m.coast;m.fixed=delay=2;
            }else m.fixed=0;
            m.canPrime=false;m.steady=0;m.verified=false;
            return;
        }
        m.coast=0;
        if(!m.fixed){
            // Acquire the extra display tick only before priming or when
            // an actual missed shot has already left an empty interval.
            bool startup=!primed && span>2;
            m.fixed=(startup || (pending && previousDelay==2) || delay==2) ? 2 : 1;
            ++locks;
        }
        m.canPrime=false;
        if(m.fixed==1 && span>=3 && (m.loss || m.error>.04f || !justProjected)){
            m.fixed=2;++safetyTrips;
        }
        // Never consume an extra tick by speeding through a moving view.
        // On a recovered one-tick stream, stay short through the gesture.
        delay=m.fixed;
        if(m.fixed==2 && !pending && span==2 && primed){
            // A new one-tick bridge is the only causal position.
            m.fixed=delay=1;
        }
        if(before>=2 && referenceSpan && !m.loss)m.steady=std::min(16u,m.steady+1);
        else m.steady=0;
    }
    uint64_t id=0;
    int64_t anchor=0, last=-1;
    unsigned sustained=0,span=0,delay=0,misses=0,slow=0,slowWarp=0,cooldown=0;
    bool due=false,lateSeen=false,primed=false;
    // Position already reached by the last camera projection and
    // residual at the next real arrival, in tenths of a display slot.
    // Store the partial step after a carry as well as a full projection.
    int reached=0, residual=0;
    unsigned split(unsigned position,int weight) const {
        return unsigned(30*int(position)+weight*residual);
    }
    // Misses in the last four real intervals. Never build a frame queue.
    unsigned slip=0;
    int64_t projected=-1;
    // Cool the optional shutter first. It must not oscillate on/off
    // every other frame when a scene sits close to the vblank budget.
    unsigned shutterPause=0,fieldPause=0;
    bool lastCurrent=false;
    void cost(bool current,double us,uint64_t periodNs){
        lastCurrent=current;
        if(current && periodNs && us>.27*(periodNs/1000.))fieldPause=90;
    }
    bool headroom(double flowUs,double warpUs,uint64_t periodNs) const {
        if(fieldPause || !periodNs || flowUs<=0 || warpUs<=0)return false;
        // A current-pair warp timing already includes flow. Use separate
        // entry and exit levels to avoid alternating quality every pair.
        return lastCurrent ? warpUs<.27*(periodNs/1000.) :
                             flowUs+warpUs<.225*(periodNs/1000.);
    }
    uint64_t unevenSeen=0;
    void displayPressure(uint64_t uneven) {
        if(fieldPause)--fieldPause;
        if(uneven!=unevenSeen)shutterPause=12;
        else if(shutterPause)--shutterPause;
        unevenSeen=uneven;
    }
    uint64_t late=0,skipped=0,quiet=0,refused=0,throttles=0;
    uint64_t queuedBridges=0;
    uint64_t bridges=0,settles=0,projects=0,duplicates=0,expired=0,queued=0;
    // A second extrapolation after a two-tick source is hazardous.
    // Require two completed, independent perspective fits to agree in
    // both central velocity and radial distortion per display period.
    Pair reference{};
    unsigned referenceSpan=0;
    bool follows(const Pair &p) const {
        if(!referenceSpan || !reference.turn || !p.turn || !p.ready() ||
           p.cut || p.quiet || p.seq==reference.seq)return false;
        float k=float(span)/float(referenceSpan);
        auto norm=[](float x,float y){return x*x+y*y;};
        float speed=norm(p.x,p.y), lens=norm(p.lx,p.ly);
        // Bound angular motion per tick, including 3-slot LCD intervals.
        const float span2=float(span)*span;
        return speed>=16 && speed<=400*span2 && lens>=4 && lens<=625*span2 &&
            norm(p.x-k*reference.x,p.y-k*reference.y)<=.0121f*speed &&
            norm(p.lx-k*reference.lx,p.ly-k*reference.ly)<=.0225f*lens;
    }
    // Braking must never reverse a projected camera on the same real
    // pair. Visual braking is shared by the two projections in Warp.
    float previousProjection=0;
    static float horizon(const Step &s){
        return s.phase==Phase::Project && s.ratio>0 && s.ratio<=.97f ?
            s.ratio : float(s.num)/s.den;
    }
    float retime(const Step &s,float change) {
        if(s.phase!=Phase::Project)return change;
        const float h=horizon(s);
        if(h<=0)return 0;
        previousProjection=std::min(h,std::max(previousProjection,h*(1.f+change)));
        if(projected==last)reached=int(previousProjection*float(span)*10.f+.5f);
        return previousProjection/h-1.f;
    }
    // A real pair longer than 1/30 s, or a held slot which proves
    // such an interval is already in progress. Do not infer input rate
    // from the requested game cap or from the generated output count.
    bool longPair(const Step &s, unsigned hz) const {
        return hz && (30u*span>hz || (s.phase==Phase::Project &&
               last>=anchor && 30*(last-anchor+1)>hz));
    }
    bool aperture(const Pair &pair,unsigned hz) const {
        return !shutterPause && panel(hz) && span>=2 && pair.ready() && !pair.cut && !pair.quiet &&
               pair.turn && pair.fast && !cooldown && !slow && !slowWarp && !misses;
    }
    bool currentPair(int64_t slot,unsigned cap,unsigned hz,const Pair &prior) const {
        return tracks(hz,cap) && span==2 && slot-anchor==2 && !due &&
               delay==1 && !cooldown && !shutterPause && !slow && !slowWarp &&
               !misses && prior.ready() && !prior.turn && !prior.quiet;
    }
    bool allowLead(const Pair &p,unsigned hz) const {
        // A late view offset depends on the availability of the prior
        // fit on *both* presentations. At 60 Hz losing just one offset
        // makes an objectionable long/short step. Keep the input brake
        // and retiming, but never shift the camera endpoints on LCD.
        return hz>60 && motion.fixed==delay && delay && motion.steady>=2 && !motion.loss &&
               motion.error<.025f && aperture(p,hz) && Motion::fit(p);
    }
    void reset() {
        motion={};
        id=0; sustained=span=delay=misses=slow=slowWarp=cooldown=0;
        fieldPause=0;lastCurrent=false;
        reference={};referenceSpan=0;previousProjection=0;
        projected=-1;reached=residual=0;slip=0;shutterPause=0;
        anchor=0;last=-1;due=lateSeen=primed=false;
    }
    void pressure(unsigned &streak) {
        if(++streak>=3){
            cooldown=4; ++throttles; misses=slow=slowWarp=0;
        }
    }
    void sample(double us,uint64_t periodNs) {
        if(periodNs && us>.60*(double(periodNs)/1000.0))shutterPause=12;
        if(periodNs && us>0.75*(double(periodNs)/1000.0))pressure(slow);
        else slow=0;
    }
    void warpSample(double us,uint64_t periodNs) {
        if(periodNs && us>.27*(double(periodNs)/1000.0))shutterPause=12;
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
        checkForecast(prior);
        unsigned before=span,previousDelay=delay;
        bool justProjected=slot>0 && projected==slot-1;
        projected=-1;
        previousProjection=0;
        referenceSpan=tracks(hz,cap) && before>=2 && prior.ready() && prior.turn &&
                      !prior.cut && !prior.quiet && !cooldown ? before : 0;
        reference=referenceSpan ? prior : Pair{};
        residual=0;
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
        // For moving views, a single on-time delivery between late
        // ones does not justify compressing two display instants into one.
        sustained=(tracks(hz,cap) && span>=3)?std::min(sustained+1,3u):0u;
        const bool halfRate=tracks(hz,cap) && span>=2 && !cooldown;
        const bool pan=halfRate && prior.ready() && prior.turn && !prior.cut && !prior.quiet;
        // E.g. 2,3,2,3 and 3,4,3,2,2,4. A single miss does not
        // change latency. Once confirmed, keep the same phase through
        // the pan; the second slot is retired when the camera settles.
        const bool arm=primed && pan && span>=3 && slip && previousDelay==1;
        slip=halfRate?((slip<<1)|unsigned(span>=3))&15u:0;
        const bool buffered=pan && (arm || (previousDelay==2 && (pending || span>=3)));
        if(sustained==3 || buffered)delay=2;
        const bool seed=!before && !primed && halfRate && span>2 && motion.canPrime && !pending;
        clockTurn(prior,halfRate,pending,justProjected,previousDelay,before);
        if(seed){
            // During startup, replace the usual native-then-hold by a
            // hold while the first real flow is measured. Only a fitted
            // moving camera gets a midpoint before the pending real.
            motion.starting=true; delay=2; due=true; lateSeen=false;
            return {Phase::Repeat,0,1,1.f,true};
        }
        motion.starting=false;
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
        // The previous analysis is on the SAME ordered queue. When it
        // misses the CPU poll once, let Confirm inspect its classification
        // on the GPU. No host read, wait or blind projection. Still charge
        // a miss and retain the normal overload protection.
        const bool ordered=!pending && paired && delay && before && halfRate && prior.valid &&
            prior.seq>prior.completed && prior.mapped && !slow && !slowWarp && !misses;
        if(!pending && paired && delay && before && (usable(prior) || ordered) && !cooldown) {
            if(ordered)++queuedBridges;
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
            // The previous slot would normally show (span - 3).
            // A new delay can put us ahead of that position. A short
            // projection followed by a five-slot gap leaves us behind.
            // Close either error over Bridge, Settle, Native in thirds,
            // reaching the exact real endpoint on its original deadline.
            if(tracks(hz,cap) && delay==2 && justProjected && span>=3)
                residual=std::clamp(reached-10*int(span-3),-10,10);
            s.num=span-delay;s.den=span;
            if(tracks(hz,cap) && delay==1 && justProjected && span==4 && reached>=15){
                // Share the remaining distance equally with the native endpoint.
                s.num=10*span+reached;s.den=20*span;
            }
            if(residual){s.num=split(s.num,2);s.den*=30;}
            // Confirm checks this candidate on the new real pair.
            // A 2 -> 5 gap needs a 2.5x trial even at constant speed.
            s.ratio=pan && before==2 && span==5?2.5f:
                std::clamp(float(span)/float(before),.5f,2.f);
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
        if(age==1 && !motion.awaiting && follows(pair)){
            if(motion.loss)--motion.loss;
            motion.error*=.875f;
        }
        checkForecast(pair);
        if(!primed && !due && age==1 && !span && !cooldown)motion.canPrime=true;
        if(motion.starting){
            motion.starting=false;
            if(age==1 && Motion::fit(pair)){
                motion.fixed=2; ++locks;
                primed=true;
            }else delay=1;
        }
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
                if(residual)return {Phase::Settle,split(n,1),30*span};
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
        // Only a continuously visible turn can bridge a two-tick source
        // followed by a four-tick miss. Stay below one pair, never chain.
        const bool extended=tracks(hz,cap) && span==2 && !shutterPause &&
            !slow && !slowWarp && !misses && !motion.loss && motion.error<.06f && follows(pair);
        const bool slowSource=tracks(hz,cap) && nominal==2 && delay==1 && (span>=3 || extended) &&
                              pair.turn && pair.ready() && !slow && !slowWarp && !misses;
        // An already late real pair can cover a third missing position
        // without extrapolating beyond one measured displacement. Require
        // consecutive camera fits, two successful projections, a checked
        // velocity prediction and no display/GPU pressure. Never chain.
        const bool third=elapsed==3 && slowSource && span>=3 && span<=5 &&
            motion.fixed==1 && motion.steady>=2 && motion.verified && motion.error<.01f &&
            !motion.loss && !shutterPause && projected==slot-1 &&
            previousProjection*span>=1.8f && follows(pair);
        if(((hz>=85 || tracks(hz,cap)) && unsigned(age)<nominal) || (elapsed>2 && !third) || (unsigned(age)>nominal && delay<2 && !slowSource))return repeat;
        // An input arriving after the nominal interval must span at
        // least age+1 slots. Only extrapolate the uncovered remainder.
        unsigned ticks=std::max(unsigned(age+1),nominal);
        if(slowSource)ticks=std::max(span,ticks);
        // Flow is a displacement over the LAST measured interval. Using
        // the next possible arrival as its duration makes alternating
        // 4/5-slot pairs speed up and slow down. Limit a second step so
        // it cannot overtake the earliest possible incoming bridge.
        const bool measured=(hz>=85 || tracks(hz,cap)) && ((delay==2 && span>=3) ||
            (nominal==2 && delay==1 && span>=2 && elapsed==1));
        float horizon=float(elapsed)/(measured?std::max(span,unsigned(age)):ticks);
        // After a carry the last displacement spans only two ticks.
        // Without consecutive evidence, stay within half that movement.
        if(extended && elapsed==2 && projected!=slot-1)return repeat;
        if(!extended && span==2 && elapsed==2 && previousProjection>=.5f)return repeat;
        if(third)horizon=std::min(.97f,3.f/span);
        else if(extended){
            // A confirmed, steady pan can approach a full pair, never
            // cross the next possible endpoint or feed a synthetic source.
            const float limit=motion.fixed==1 && motion.steady>=2 &&
                motion.error<.01f ? .97f : .85f;
            horizon=elapsed==1?.5f:limit;
        }
        else if(motion.fixed && elapsed==2 && span==3 && !motion.loss &&
                projected==slot-1 && !shutterPause && follows(pair))
            horizon=2.f/3.f;
        else if(tracks(hz,cap) && nominal==2 && delay==2 && span==2 && pair.turn)
            horizon=elapsed==1?.35f:.50f;
        if(3*elapsed>2*ticks || !usable(pair))return repeat;
        if(Motion::fit(pair)){
            motion.predicted=true;
            motion.issued=pair.seq;
            motion.vx=pair.x/span;motion.vy=pair.y/span;
        }
        if(pair.turn && !slow && !slowWarp && (horizon<=.5f || extended || projected==slot-1)){
            projected=slot;
            reached=int(horizon*float(span)*10.f+.5f);
        }
        ++projects;
        // Keep the conservative horizon for unmodelled motion. Only
        // a corroborated camera ray may use this measured horizon.
        return {Phase::Project,elapsed,ticks,horizon};
    }
};
