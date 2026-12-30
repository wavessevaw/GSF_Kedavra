// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "kfg_sched.h"

// At most one real endpoint is pending. Reconstruct the time between two
// commits on arrival; extrapolate only when a display slot lacks a new commit.
// Anchors are display slots rather than paints. No CPU wait and no FIFO drain.
#define KFG_PANEL_CLOCK 1
#define KFG_MOTION_LOCK 1
#define KFG_MEDIA_CLOCK 1
struct KfgForecast {
    static constexpr bool interpolateOnly(unsigned hz) {return hz==60;}
    static constexpr bool panel(unsigned hz) {return hz==60 || hz==80 || hz>=85;}
    static constexpr bool tracks(unsigned hz,unsigned cap) {
        return !interpolateOnly(hz) && panel(hz) && cap*2==hz;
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
        float zoom=0,spin=0;
        bool radial() const {
            return ready() && !cut && !quiet && !turn && std::abs(zoom)>=2.f &&
                   std::abs(zoom)<96.f && std::abs(spin)<.35f*std::abs(zoom) &&
                   x*x+y*y<.55f*zoom*zoom;
        }
        bool ready() const { return valid && seq && seq<=completed && mapped; }
    };
    struct Step {
        Phase phase;
        unsigned num=0,den=1;
        float ratio=1.f;
        bool analyze=false;
        bool resumed=false;
        float analysisRatio(float observed,bool fractional) const {
            if (observed<=0) return observed;
            if (fractional) return 1.f;
            return resumed && phase==Phase::Bridge ? ratio : observed;
        }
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
        unsigned mediaSpan=0;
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
        // A source-clock prediction expected an equal *displacement*.
        // Check the hypothesis actually used at issue time, never pick
        // whichever of two clocks happens to score better afterwards.
        unsigned ticks=m.mediaSpan?m.mediaSpan:span;
        float dx=p.x/ticks-m.vx,dy=p.y/ticks-m.vy;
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
            // One inconclusive fit at a 3-slot arrival must not collapse
            // an established 2-tick delay to 1. Doing so spends a second
            // tick on this bridge, then stalls when lock is reacquired.
            // Retain timing only. Readiness, cut and pressure checks on
            // the actual bridge/settle are unchanged.
            const bool coastLong=m.fixed==2 && previousDelay==2 && span==3 &&
                !pending && !m.coast && media.active && !justProjected &&
                p.valid && p.mapped && !slow && !slowWarp && !misses && !shutterPause;
            if((m.fixed==2 || (previousDelay==2 && m.loss)) && !p.quiet && m.coast<3 &&
               ((pending && span==2) || coastLong)){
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
        // Do not insert another delay tick because the old display
        // clock lost a vote *before* a fractional turn was confirmed.
        const bool sameTurn=media.active && justProjected && span==3 &&
            !matrix.conflict && matrix.vote>.25f && Fractional::same(media.sample,p);
        if(m.fixed==1 && span>=3 && !sameTurn && (m.loss || m.error>.04f || !justProjected)){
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
    float previousZoom=0;
    unsigned zoomSpan=0, wakeWindow=0;
    unsigned sustained=0,span=0,delay=0,misses=0,slow=0,slowWarp=0,cooldown=0;
    bool due=false,lateSeen=false,primed=false,restarting=false;
    bool pairOnly=false, firstThird=false;
    // Position already reached by the last camera projection and
    // residual at the next real arrival, in tenths of a display slot.
    // Store the partial step after a carry as well as a full projection.
    int reached=0, residual=0;
    unsigned projectionSpan=0;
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
        if(media.corrected)media.position=1.f+previousProjection;
        if(projected==last)reached=int(previousProjection*float(projectionSpan)*10.f+.5f);
        return previousProjection/h-1.f;
    }
    // A real pair longer than 1/30 s, or a held slot which proves
    // such an interval is already in progress. Do not infer input rate
    // from the requested game cap or from the generated output count.
    bool longPair(const Step &s, unsigned hz) const {
        return hz && (30u*span>hz || (s.phase==Phase::Project &&
               last>=anchor && 30*(last-anchor+1)>hz));
    }
    bool pauseCanopy() const {
        return shutterPause || fieldPause || cooldown || slow || slowWarp || misses;
    }
    bool aperture(const Pair &pair,unsigned hz) const {
        return !interpolateOnly(hz) && !shutterPause && panel(hz) && span>=2 && pair.ready() && !pair.cut && !pair.quiet &&
               pair.turn && pair.fast && !cooldown && !slow && !slowWarp && !misses;
    }
    bool currentPair(int64_t slot,unsigned cap,unsigned hz,const Pair &prior) const {
        // The first pan after a stationary view has no trustworthy
        // direction in the previous pair. Confirm from the current pair
        // even after a longer hold if the compositor has spare time.
        const auto gap=slot-anchor;
        const bool regular=span==2 && gap==2 && delay==1;
        const bool restart=span>=2 && span<=5 && gap>=2 && gap<=5 &&
            (gap>=3 || !prior.radial()) && (delay==1 || delay==2) && !prior.cut && prior.x*prior.x+prior.y*prior.y<4.f;
        // An identical pair is what a stop looks like. With GPU margin,
        // analyse the incoming pair itself for a short reversal window.
        // Never project a parked view, or pay for this during a long pause.
        const bool waking=prior.quiet && !prior.cut && wakeWindow &&
            span>=2 && span<=5 && gap>=2 && gap<=5;
        return tracks(hz,cap) && (regular || restart || waking) && !due &&
               !cooldown && !shutterPause && !slow && !slowWarp &&
               !misses && prior.ready() && !prior.turn && (!prior.quiet || waking);
    }
    bool allowLead(const Pair &p,unsigned hz) const {
        // A late view offset depends on the availability of the prior
        // fit on *both* presentations. At 60 Hz losing just one offset
        // makes an objectionable long/short step. Keep the input brake
        // and retiming, but never shift the camera endpoints on LCD.
        return !matrix.conflict && matrix.reliability>.8f && hz>60 && motion.fixed==delay && delay && motion.steady>=2 && !motion.loss &&
               motion.error<.025f && aperture(p,hz) && Motion::fit(p);
    }
    // Match direction in image space, not gamepad space. Each cell retains
    // decaying evidence for equal displacement per source vs per refresh.
    // The grid cannot initiate motion or certify a stale/unfinished pair.
    struct DirectionMatrix {
        struct Cell {float vote=0, mass=0;uint32_t seen=0;};
        Cell cells[46][8]{};
        unsigned span=0, ring[12]{}, used=0, head=0, sum=0;
        uint32_t serial=0;
        // A first long pair may have a centre estimate before there is
        // a reliable perspective term. It can supply cadence evidence
        // only after independent, fully fitted pairs confirm the motion.
        unsigned warm=0;
        Pair initial{};
        Pair prior{};
        float fps=0, vote=0, reliability=1;
        bool conflict=false;
        static float square(float x,float y){return x*x+y*y;}
        static float error(const Pair &a,const Pair &b,float ratio){
            return square(b.x-ratio*a.x,b.y-ratio*a.y)/std::max(4.f,square(b.x,b.y));
        }
        // Result is bilinear even at the 7 -> 0 angular boundary. We
        // never round a source rate to select a hard motion policy.
        float blend(float rate,float sector,float sample,float weight){
            rate=std::clamp(rate,1.f,45.f);
            int i=std::min(44,int(rate)), j=int(sector);
            float x=rate-i,y=sector-j;
            float total=0,mass=0;
            for(int a=0;a<2;a++)for(int b=0;b<2;b++){
                float w=(a?x:1-x)*(b?y:1-y);
                if(w<=0)continue;
                auto &e=cells[i+a][(j+b)&7];
                float decay=1.f/(1.f+.06f*float(serial-e.seen));
                if(serial-e.seen>120)decay=0;
                e.vote=e.vote*decay+sample*w*weight;
                e.mass=e.mass*decay+w*weight;
                e.seen=serial;
                total+=w*e.vote;mass+=w*e.mass;
            }
            return total/(mass+.1f);
        }
        void observe(const Pair &p,unsigned dt,unsigned hz){
            if(!p.ready() || !dt || dt>5 || prior.seq==p.seq)return;
            if(p.cut){*this={};return;}
            ++serial;
            sum=sum-ring[head]+dt;
            ring[head]=dt;head=(head+1)%12;
            used=std::min(12u,used+1);
            fps=float(used*hz)/sum;
            conflict=false;reliability=1;vote=0;
            if(serial==1 && dt==3 && !p.quiet && !p.turn &&
               square(p.x,p.y)>=36.f){initial=p;warm=1;}
            else if(warm){
                float a=error(initial,p,1.f),b=error(initial,p,2.f/3.f);
                if(warm<4 && dt==2 && Motion::fit(p) && a<.0144f && 4*a<b &&
                   (warm==1 || error(prior,p,1.f)<.0036f))++warm;
                else warm=0;
            }
            if(Motion::fit(p)){
                float sector=std::atan2(p.y,p.x)*1.273239545f;
                if(sector<0)sector+=8;
                float sample=0,weight=0;
                if(Motion::fit(prior) && span){
                    float frame=error(prior,p,1.f);
                    float clock=error(prior,p,float(dt)/span);
                    float best=std::min(frame,clock);
                    conflict=prior.x*p.x+prior.y*p.y<=0 || best>.09f;
                    reliability=std::clamp(1.f-12.f*best,0.f,1.f);
                    if(!conflict && dt!=span){
                        sample=(clock-frame)/(clock+frame+.0001f);
                        weight=reliability;
                    }
                }
                vote=blend(fps,sector,sample,weight);
            }else reliability=0;
            span=dt;prior=p;
        }
    } matrix;
    int displayTicks(unsigned slots,unsigned hz) const {
        if(!media.corrected)return shutterTicks(slots,hz);
        return int(.5f+(hz==60?1.5f:1.f)/media.stride);
    }
    bool displayAperture(const Pair &p,bool normal) const {
        if(!media.corrected)return normal;
        return (p.x*p.x+p.y*p.y)*media.stride*media.stride>=64.f;
    }
    // Games which advance the camera at a steady rate per REAL frame
    // can latch at 2,3,2,... display ticks. Only these turns need a
    // separate media clock. A simulation already timed to vblank has
    // proportional displacement and must retain the ordinary schedule.
    struct Fractional {
        static constexpr unsigned width=32;
        unsigned intervals[width]{}, n=0, proof=0, window=0, policy=0;
        bool active=false, corrected=false;
        Pair sample{};
        float phase=0, stride=0, position=0;
        int64_t tick=-1;

        static bool same(const Pair &a,const Pair &b, bool locked=false){
            auto sq=[](float x,float y){return x*x+y*y;};
            return Motion::fit(a) && Motion::fit(b) &&
                sq(a.x-b.x,a.y-b.y)<(locked?.0144f:.0036f)*sq(b.x,b.y) &&
                sq(a.lx-b.lx,a.ly-b.ly)<.0324f*sq(b.lx,b.ly);
        }
        // Every latch bounds its content time in a one-tick interval.
        // Intersect the slopes of all such bounds, then centre the
        // remaining uncertainty in the phase of the latest source.
        bool fit(unsigned dt,float &at,float &step){
            for(unsigned i=std::min(n,width-1);i>0;--i)intervals[i]=intervals[i-1];
            intervals[0]=dt;n=std::min(width,n+1);
            if(n<2)return false;
            float lo=2,hi=5,age[width+1]{};
            window=0;
            for(unsigned i=1;i<=n;++i){
                float previousLo=lo,previousHi=hi;
                unsigned previousWindow=window;
                window|=1u<<intervals[i-1];
                age[i]=age[i-1]+intervals[i-1];
                for(unsigned j=0;j<i;++j){
                    lo=std::max(lo,(age[i]-age[j]-1)/(i-j));
                    hi=std::min(hi,(age[i]-age[j]+1)/(i-j));
                }
                // On an FPS change retain the longest feasible suffix
                // instead of waiting for the old 32 pairs to age out.
                if(lo>=hi){
                    n=i-1;lo=previousLo;hi=previousHi;window=previousWindow;
                    // Retain a confirmed turn through a three-interval suffix.
                    // Acquiring on a new regime still needs the longer proof.
                    if(n<(active?3u:4u))return false;
                    break;
                }
            }
            if(lo>=hi || (window&(window-1))==0)return false;
            const float period=.5f*(lo+hi);
            // age[i] = i*period + e(now) - e(then), 0 <= e < 1.
            float a=0,b=1;
            for(unsigned i=1;i<=n;++i){
                a=std::max(a,age[i]-i*period);
                b=std::min(b,age[i]-i*period+1);
            }
            if(b<a)return false;
            step=1.f/period;
            // Keep the target inside the real pair through the normal
            // endpoint. A later slot may still use the existing bounded
            // projection, but the fit never requests an additional one.
            at=1.f-(std::min(period,1.f+policy)-.5f*(a+b))*step;
            return true;
        }
    } media;
    // Keep motion estimation, pressure and the fallback clock running.
    // Only redistribute existing or pending phases inside real endpoints.
    Step align(Step s,const Pair &p,bool arrival,bool spare){
        if(pairOnly)return s;
        auto &m=media;
        // held() leaves last untouched on a second compositor paint
        // targeting the same vblank. It is not a missed display slot.
        if(!arrival && s.phase==Phase::Repeat && m.tick==last)return s;
        const int64_t age=last-anchor;
        // Don't collapse a previously advanced interpolation position
        // into a near-identical fallback midpoint. No extra dispatch.
        auto release=[&]() {
            if(m.corrected && m.policy==2 && age==1 && !arrival && p.ready() && !p.cut &&
               !p.quiet && s.phase==Phase::Settle && m.tick+1==last){
                s.num=unsigned((1.f+m.position)*512.f+.5f);s.den=1024;
            }
            m={};return s;
        };
        if(!spare || matrix.conflict || !delay || delay>2 || (m.policy && m.policy!=delay) || cooldown || slow || slowWarp || shutterPause ||
           misses || !Motion::fit(p) || span<2 || span>5 ||
           (m.tick>=0 && last!=m.tick+1))return release();
        // Hysteresis only while a fractional source clock is already
        // established. A small velocity-fit fluctuation must not reset
        // the phase history. Never use it to start projection or to
        // override a conflict, pressure, cut, or missing measurement.
        const bool locked=m.active && matrix.vote>.5f && matrix.reliability>.8f &&
            delay==2 && span<=3 && m.stride>=1.f/3.f;
        if(arrival){
            if(!s.analyze || (s.phase!=Phase::Carry && s.phase!=Phase::Bridge)){
                m={};return s;
            }
            if(!Fractional::same(m.sample,p,locked) || p.seq==m.sample.seq)m={};
            m.sample=p; m.policy=delay;
            if(referenceSpan>=2 && referenceSpan<=5)m.proof|=1u<<referenceSpan;
            float phase=0,stride=0;
            // Equal-motion evidence can acquire the clock sooner.
            // A stable source-paced turn can cross integer FPS bins
            // without falling out of lock. Measured reversal always wins.
            if(matrix.warm==4 && m.n>=1 && !m.active && delay==1 && span==2 &&
               referenceSpan==2 && !motion.loss){
                m.n=0;
                for(unsigned dt:{3u,2u,2u,2u})m.fit(dt,phase,stride);
                m.proof|=1u<<3;
            }
            bool valid=m.fit(span,phase,stride);
            // The one long latch can slide out of the window after a
            // long run of doubles. Ease back to the midpoint clock
            // rather than paying all the accumulated phase in one tick.
            if(m.active && !valid && delay==1 && span==2 && m.n==Fractional::width &&
               m.window==(1u<<2) && m.position<.98f){
                phase=stride=.5f;
                valid=true;
            }
            m.active=valid && (m.proof&m.window)==m.window && !matrix.conflict && matrix.vote>-.25f &&
                (m.active || m.n>=5 || matrix.vote>.25f);
            if(m.active){
                // Converge smoothly instead of jumping to the fitted time.
                float natural=m.position+stride-1;
                float slew=.025f+.018f*std::max(0.f,matrix.vote);
                m.phase=std::clamp(std::clamp(phase,natural-slew,natural+slew),0.f,1.f-(delay-.98f)*stride);
                // If a projection already spent part of this pair, reserve
                // half the remaining distance for the next endpoint.
                if(delay==1 && m.position>1.f)m.phase=std::min(m.phase,.5f*m.position);
                m.stride=stride;
            }
        }else if(!Fractional::same(m.sample,p,locked) || age<1 || age>4 ||
                 (s.phase!=Phase::Native && s.phase!=Phase::Settle &&
                  s.phase!=Phase::Project))return release();
        m.corrected=false;
        m.tick=last;
        if(!m.active){
            m.position=s.phase==Phase::Native?1.f:s.phase==Phase::Project?1.f+horizon(s):float(s.num)/s.den;
            return s;
        }
        const float u=m.phase+float(age)*m.stride;
        m.corrected=true;
        if(s.phase==Phase::Project){
            // Shorten the existing projection only. Never undo braking,
            // extend a forecast, or change scheduled holds into predictions.
            float h=std::min(horizon(s),std::max(.001f,u-1.f));
            // A missed half-rate arrival leaves three moves to the
            // next possible real endpoint. Divide the remaining distance
            // across those moves without extending any forecast.
            if(delay==1 && age==2 && span==2)
                h=std::min(h,std::max(.001f,(2.f*m.position-1.f)/3.f));
            if(motion.predicted)motion.mediaSpan=span;
            s.ratio=h;
            // Do not let a conservative camera clock leave an object
            // projecting beyond it on the very same presentation.
            if(h<float(s.num)/s.den){
                s.num=std::max(1u,unsigned(h*1024.f));s.den=1024;
            }
            m.position=1.f+h;
            return s;
        }
        if(u<=.012f && arrival){
            m.position=0;
            if(s.phase==Phase::Bridge)--bridges;
            return {Phase::Carry,0,1,1.f,true};
        }
        if(u>=.988f && age==delay){
            m.position=1;
            if(s.phase==Phase::Settle)--settles;
            return {Phase::Native};
        }
        if(s.phase==Phase::Carry)++bridges;
        if(s.phase==Phase::Native)++settles;
        unsigned num=std::clamp(unsigned(u*1024.f+.5f),1u,1023u);
        m.position=float(num)/1024.f;
        return {arrival?Phase::Bridge:Phase::Settle,num,1024,1.f,arrival};
    }
    void reset() {
        media={};matrix={};previousZoom=0;zoomSpan=wakeWindow=0;
        pairOnly=firstThird=false;
        motion={};
        id=0; sustained=span=delay=misses=slow=slowWarp=cooldown=0;
        fieldPause=0;lastCurrent=false;
        reference={};referenceSpan=0;previousProjection=0;
        projected=-1;projectionSpan=0;reached=residual=0;slip=0;shutterPause=0;
        anchor=0;last=-1;due=lateSeen=primed=restarting=false;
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
    // 60 Hz: play the real timeline two vblanks behind the latch. A two-slot
    // pair A,B retires A on B's arrival, then shows the midpoint. For a
    // three-slot pair A was already shown: issue 1/3 now and 2/3 next.
    // The following tick always belongs to B, even on a new arrival.
    // Longer gaps hold at a real endpoint. No time beyond B is synthesized.
    Step arrive60(uint64_t source,int64_t slot,bool adjacent) {
        const bool owed=due;
        span=(id && source>id && adjacent && slot>anchor && slot-anchor<=5)
            ?unsigned(slot-anchor):0u;
        id=source;
        last=anchor=slot;
        firstThird=due=lateSeen=false;
        delay=0;
        if(cooldown){
            --cooldown; ++skipped;
        }else if(span>=2){
            delay=2;
            due=true;
            if(owed)return {Phase::Carry,0,1,1.f,true};
            if(span==2)return {Phase::Repeat,0,1,1.f,true};
            // Both inputs are available. Cut detection, bidirectional
            // selection and this first warp are ordered on the GPU.
            firstThird=true;
            ++bridges;
            return {Phase::Bridge,1,3,1.f,true};
        }
        // An early commit, discontinuity or pressure cancels the backlog.
        if(owed)++expired;
        return {Phase::Native};
    }
    Step held60(const Pair &pair,int64_t age) {
        if(!due)return {Phase::Repeat};
        if(age==1 && !cooldown){
            // A submitted pair can be consumed in queue order. Never read
            // incomplete statistics on the host. Pair warp tests cuts too.
            const bool ordered=pair.valid && pair.mapped && pair.seq>pair.completed &&
                               !slow && !slowWarp && !misses;
            if(ordered || usable(pair)){
                if(ordered)++queued;
                ++settles;
                return firstThird?Step{Phase::Settle,2,3}:Step{Phase::Settle,1,2};
            }
            return {Phase::Repeat};
        }
        due=false;
        return {Phase::Native};
    }
    Step arrive(uint64_t source,int64_t slot,unsigned cap,unsigned hz,bool adjacent,
                const Pair &prior,bool freshField=false) {
        if(pairOnly!=interpolateOnly(hz)){reset();pairOnly=interpolateOnly(hz);}
        if(pairOnly)return arrive60(source,slot,adjacent);
        if(!adjacent || prior.cut || !prior.ready())wakeWindow=0;
        else if(!prior.quiet && (Motion::fit(prior) || prior.radial()))wakeWindow=4;
        else if(wakeWindow)--wakeWindow;
        matrix.observe(prior,span,hz);
        checkForecast(prior);
        unsigned before=span,previousDelay=delay;
        zoomSpan=prior.radial()?before:0;
        previousZoom=prior.zoom;
        bool justProjected=slot>0 && projected==slot-1;
        // Confirm must test the velocity actually used by the
        // projector, including a restart after a stationary hold.
        // The first real displacement after a parked interval covered
        // fewer moving slots than the full latch interval.
        const bool fromRest=restarting && !justProjected && prior.turn &&
                            previousDelay==2 && before>3 && prior.ready() && !prior.cut;
        const unsigned forecastTicks=justProjected && projectionSpan?projectionSpan:
            (fromRest?previousDelay+1:before);
        projectionSpan=0;
        projected=-1;
        previousProjection=0;
        referenceSpan=tracks(hz,cap) && before>=2 && prior.ready() && prior.turn &&
                      !prior.cut && !prior.quiet && !cooldown ? before : 0;
        reference=referenceSpan ? prior : Pair{};
        residual=0;
        restarting=false;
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
        const bool wake=freshField && prior.ready() && prior.quiet && !prior.cut &&
            tracks(hz,cap) && span>=2 && !slow && !slowWarp && !misses;
        if(!pending && paired && delay && before && (wake || usable(prior) || ordered) && !cooldown) {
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
            // Restart from rest: the old endpoint stayed on screen
            // through the gap. A newly measured pair has delay+1 moves
            // left, independent of how long the endpoint was held.
            if(freshField && span>=3 && !justProjected && !prior.turn &&
               !prior.cut && !prior.radial() && prior.x*prior.x+prior.y*prior.y<4.f){
                restarting=true;
                s.num=1;s.den=delay+1;
            }
            if(tracks(hz,cap) && delay==1 && justProjected && span==4 && reached>=15){
                // Share the remaining distance equally with the native endpoint.
                s.num=10*span+reached;s.den=20*span;
            }
            if(residual){s.num=split(s.num,2);s.den*=30;}
            // Confirm checks this candidate on the new real pair.
            // A 2 -> 5 gap needs a 2.5x trial even at constant speed.
            // Restart from a stationary hold. Analysis and presentation
            // must use the same three moving ticks. Counting the held
            // fourth as motion adds false acceleration in Settle.
            s.resumed=fromRest || (before==4 && forecastTicks==3);
            s.ratio=pan && forecastTicks==2 && span==5?2.5f:
                std::clamp(float(span)/float(forecastTicks),.5f,2.f);
            ++bridges;
        }
        lateSeen=false;
        return s;
    }
    Step held(uint64_t current,int64_t slot,unsigned cap,unsigned hz,const Pair &pair){
        Step repeat{Phase::Repeat};
        if(pairOnly!=interpolateOnly(hz)){reset();pairOnly=interpolateOnly(hz);return repeat;}
        if(!id || id!=current || slot<=last || slot<=anchor)return repeat;
        last=slot;
        int64_t age=slot-anchor;
        if(pairOnly)return held60(pair,age);
        if(age==1 && !motion.awaiting && follows(pair)){
            if(motion.loss)--motion.loss;
            motion.error*=.875f;
        }
        matrix.observe(pair,span,hz);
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
                if(restarting)return {Phase::Settle,unsigned(age)+1,delay+1};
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
        // A four-slot interval that started from rest was shown in
        // three equal moves. Continue that visible velocity through
        // at most two missing ticks. Never switch to the faster
        // clock midway through a projection or under GPU pressure.
        const bool resume=restarting && span==4 && delay==2 && elapsed<=2 &&
            (elapsed==1 || (projected==slot-1 && projectionSpan==3)) &&
            Motion::fit(pair) && !matrix.conflict && !shutterPause && !fieldPause &&
            !slow && !slowWarp && !misses && !cooldown;
        projectionSpan=resume?delay+1:span;
        if(resume)horizon=float(elapsed)/projectionSpan;
        if(Motion::fit(pair)){
            motion.predicted=true;motion.mediaSpan=0;
            motion.issued=pair.seq;
            motion.vx=pair.x/projectionSpan;motion.vy=pair.y/projectionSpan;
        }
        if(pair.turn && !slow && !slowWarp && (horizon<=.5f || extended || projected==slot-1)){
            projected=slot;
            reached=int(horizon*float(projectionSpan)*10.f+.5f);
        }
        ++projects;
        // Keep the conservative horizon for unmodelled motion. Only
        // a corroborated camera ray may use this measured horizon.
        // Full-tick progress for a corroborated push-in. A near-zero centre
        // does not imply a static image. Do not extrapolate further, create
        // new slots or accelerate a camera from a single ambiguous fit.
        if(tracks(hz,cap) && elapsed==1 && span==2 && delay==1 &&
           !slow && !slowWarp && !misses && !shutterPause && pair.radial() &&
           zoomSpan>=2 && zoomSpan<=3 && pair.zoom*previousZoom>0.f){
            const float scale=(pair.zoom*zoomSpan)/(previousZoom*span);
            if(scale>.70f && scale<1.40f)return {Phase::Project,1,2,.5f};
        }
        return {Phase::Project,elapsed,ticks,horizon};
    }
};
