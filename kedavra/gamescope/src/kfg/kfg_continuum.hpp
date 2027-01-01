// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kfg_pair_clock.hpp"

// One clock for delivery, a second estimate for the pose at each real endpoint.
// commit_t::Signal is an availability timestamp, NOT a game simulation timestamp.
// It gets a vote only during a sustained turn at a stable non-integral cadence.
struct KfgContinuum {
    using Clock=KfgPairClock;
    using Pair=KfgForecast::Pair;
    struct Stamp {
        Clock::Point point{};
        uint64_t ns=0;
        float age=0, duration=0, request=0, applied=0;
        int64_t previousTick=-1;
        float previousPhase=0;
        bool seen=false, cruise=false;
    };
    Stamp a{},b{},c{};
    float ages[12]{},meanSpan=0,vx=0,vy=0;
    unsigned samples=0,next=0,stable=0,verified=0,unstable=0;
    bool velocity=false;
    int64_t last=-1;
    uint64_t adjusted=0, endpoints=0, declined=0;
    // Keep diagnostic totals across history invalidation, never across apps.
    void reset(){
        a=b=c={}; next=samples=stable=verified=0; velocity=false; meanSpan=0; last=-1;
    }
    void observe(const Pair &p){
        if(c.seen || !c.ns || !c.duration || !p.ready())return;
        c.seen=true;
        const float x=p.x/c.duration,y=p.y/c.duration;
        float speed=x*x+y*y, dx=x-vx,dy=y-vy;
        bool valid=p.turn && !p.cut && !p.quiet && speed>9.f &&
            speed<65536.f && std::abs(p.spin)<3.f;
        // A 3/4 slot switch at constant source speed should barely change
        // motion per signal-time unit. Quantized content fails this test.
        c.cruise=valid && velocity && dx*dx+dy*dy<.0121f*speed;
        // Require an observed transition between a short and a long
        // interval. Equal spans alone cannot identify the scene clock.
        if(!c.cruise)verified=0;
        else if(a.ns && c.point.tick-b.point.tick!=b.point.tick-a.point.tick)verified=16;
        else if(verified)--verified;
        c.cruise=c.cruise && verified;
        vx=x;vy=y;velocity=valid;
    }
    void push(Clock::Point point, uint64_t ready, uint64_t target, uint64_t period){
        if(!ready || !period || target<ready || (target-ready)/period>=2 ||
           (c.ns && (ready<=c.ns || point.tick<=c.point.tick))){
            if(ready && period && target>=ready && (target-ready)/period>=2)unstable=30;
            reset();return;
        }
        Stamp stamp{};
        stamp.point=point;stamp.ns=ready;
        stamp.age=float(target-ready)/float(period);
        const auto gap=point.tick-c.point.tick;
        float d=c.ns?float(ready-c.ns)/float(period):0.f;
        if(unstable)--unstable;
        // A two/five-slot burst, even when the producer itself was on time,
        // indicates lost compositor margin. Retire the optional path for
        // approximately one second, independent of the cadence estimate.
        if(c.ns && (gap<3 || gap>4))unstable=30;
        if(!c.ns || (gap!=3 && gap!=4) || d<3.035f || d>3.965f ||
           (meanSpan>0 && std::abs(d-meanSpan)>.086f) ||
           std::abs((float(gap)+c.age-stamp.age)-d)>.13f){
            reset();
        }else{
            stamp.duration=d;
            meanSpan=stable?.75f*meanSpan+.25f*d:d;
            stable=std::min(stable+1,24u);
        }
        a=b;b=c;c=stamp;
        ages[next]=stamp.age;next=(next+1)%12;samples=std::min(samples+1,12u);
        if(stable<9 || !velocity || unstable)return;
        float low=ages[0],high=low;
        for(unsigned i=1;i<samples;++i){
            low=std::min(low,ages[i]);high=std::max(high,ages[i]);
        }
        if(high-low>.986f){unstable=30;return;}
        if(high-low<.26f)return;
        // Only move the presentation time BACK WITHIN the completed pair.
        // Advancing it would require the next solve in this same composite.
        float req=stamp.age-.5f*(low+high);
        c.request=req<-.085f?std::max(-.42f,req):0.f;
    }
    void apply(Clock &clock,Clock::Draw &draw,const KfgForecast &f,
               int64_t n,unsigned hz,bool arrival,const Pair &pair,
               uint64_t ready,uint64_t target,uint64_t period,bool spare){
        if(n<=last)return;
        if(hz<80 || f.delay!=3 || f.cooldown || f.misses ||
           (last>=0 && n!=last+1) || (arrival && !draw.analyze) ||
           (pair.ready() && pair.cut)){
            reset();return;
        }
        observe(pair);  // the field belongs to the previous real on arrival
        if(arrival)push(clock.latest,ready,target,period);
        last=n;
        if(!draw.right.id || !c.ns)return;
        if(!spare || f.pauseCanopy()){
            if(c.cruise && c.request<0)++declined;
            return;
        }
        bool current=c.point.id==draw.right.id;
        Stamp &r=current?c:b;
        const Stamp &l=current?b:a;
        if(!r.duration || r.point.id!=draw.right.id || !l.ns ||
           r.point.tick!=draw.right.tick || !pair.ready() ||
           (!arrival && !current))return;
        // The carried portion belongs to the already displayed left pose.
        // On an immediate solve only its predecessor can qualify a clock.
        const bool ok=arrival && current?l.cruise:r.cruise;
        if(!ok)return;
        // A budget or confidence change can leave the preceding phase
        // unadjusted. Keep space for two opposing Pulse residuals even then.
        const float span=float(r.point.tick-l.point.tick);
        if(span!=3.f && span!=4.f)return;
        const float prior=r.previousTick==draw.tick-1?r.previousPhase:
            float(draw.tick-1-l.point.tick)/span;
        const float floor=prior+.17f;
        if(draw.generated()){
            if(draw.left.id!=l.point.id)return;
            float t=draw.phase();
            float delta=((1.f-t)*l.applied+t*r.request)/r.duration;
            if(delta>=-.0005f || t+delta<.10f)return;
            draw.subphase=std::max(floor,t+delta);
        }else{
            if(r.request>=0 || draw.tick!=r.point.tick)return;
            // Last opportunity to consume this pair before scratch is reused.
            // There is never a new solve, queue, projection, or extra flip.
            draw.left=l.point;
            draw.subphase=std::max(floor,1.f+r.request/r.duration);
            r.applied=(draw.subphase-1.f)*r.duration;
            clock.witnessEnd=r.point.tick;
            ++endpoints;
        }
        r.previousPhase=draw.subphase;
        r.previousTick=draw.tick;
        ++adjusted;
    }
};

// A percentile of measured stand-alone warp costs, in microseconds.
// Combined solves have a different critical path and cannot train this bound.
struct KfgWarpBudget {
    double costs[24]{},p95=0;
    unsigned at=0,count=0;
    void sample(double us){
        if(!(us>0 && us<1e6))return;
        costs[at]=us; at=(at+1)%24; count=std::min(count+1,24u);
        double high=0,second=0;
        for(unsigned i=0;i<count;++i){
            const auto v=costs[i];
            if(v>=high){second=high;high=v;}else second=std::max(second,v);
        }
        p95=count>=20?second:high;
    }
    bool fits(uint64_t now,uint64_t target,uint64_t period) const {
        return count>=6 && target>now && p95>0 && p95*1000.<.24*period &&
               p95*1000.+period*.05<double(target-now);
    }
};
