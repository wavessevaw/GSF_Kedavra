// SPDX-License-Identifier: GPL-3.0-or-later
// Scheduler simulation with ideal completed real-pair camera estimates.
// These are planned slot classes. Actual KMS flips are counted separately.
#include "kfg_vector.hpp"
#include <cassert>
#include <cstdio>

using F=KfgForecast;
using P=F::Phase;

struct Clock {
    F f;
    KfgVector a;
    F::Pair p{};
    unsigned source=0;
    bool fresh=false;
    F::Step tick(int t,bool arrive,bool room=true,float speed=12,float joint=1) {
        if(arrive)++source;
        auto raw=a.plan(f,t,source,90,arrive,source>1,p,room,fresh);
        assert(!fresh || (arrive && room && raw.analyze && raw.phase==P::Bridge));
        assert(a.live && f.id==source && f.last==t);
        auto s=f.align(raw,p,arrive,room);
        fresh=fresh && s.phase==P::Bridge;
        assert(s.analyze==raw.analyze && (!s.analyze || arrive));
        float old=a.priorT;
        float offset=a.adjust(s,0,joint);
        assert(s.den && std::isfinite(offset) && std::isfinite(s.ratio));
        assert(a.projecting==(s.phase==P::Project));
        if(s.phase==P::Project){
            assert(!arrive && p.ready() && !p.cut && !p.quiet && !f.cooldown);
            assert(a.priorT>=old && a.priorT<=.97f && a.priorT>0);
            assert(std::abs(a.priorT-F::horizon(s))<1e-5f && !offset);
        }
        if(s.generated())assert(s.num>0 && s.num<s.den);
        if(arrive){
            // Pair available only after the current scheduling decision.
            float x=speed*f.span;
            p={s.analyze,source,source,true,false,false,true,true,x,0,.6f*x,0};
        }
        return s;
    }
};

static void run(int rate) {
    Clock c;
    int next=0, count=0, real=0,retimed=0,project=0,between=0,hold=0;
    int slotsB=0, slotsA=0, reversals=0;
    double prev=0,peak=0;
    // 2 s warm up, 10 s measured. Dynamic cadence also crosses 2 -> 5
    // display slots without a policy reset.
    constexpr int dynamic[]={2,3,4,4,3,5,4,3,2,5,3,4,5,4,3,2,2,3};
    for(int t=0;t<1080;t++){
        bool arrival=t==next;
        auto s=c.tick(t,arrival);
        if(arrival){
            next=rate?((count+1)*90+rate-1)/rate:t+dynamic[count%18];
            ++count;
        }
        double shown=c.f.anchor;
        if(s.phase==P::Project)shown+=c.f.span*F::horizon(s);
        if(s.phase==P::Bridge || s.phase==P::Settle)
            shown-=c.f.span*(1.-double(s.num)/s.den);
        if(s.phase==P::Carry)shown-=c.f.span;
        if(s.phase==P::Repeat)shown=prev;
        if(t>=180){
            if(c.a.between)++slotsB;else ++slotsA;
            if(s.phase==P::Repeat)++hold;
            else if(!s.generated())++real;
            else if(c.a.between)++between;
            else if(s.phase==P::Project)++project;
            else ++retimed;
            if(shown<prev-.001)++reversals;
            peak=std::max(peak,std::abs(shown-(t-c.f.delay)));
        }
        prev=shown;
    }
    assert(slotsA==450 && slotsB==450);
    assert(real+retimed+project+between+hold==900 && !reversals);
    if(rate){
        // One terminal virtual endpoint can clamp to .97 instead of
        // 1.0, leaving .03 tick undershoot on a two-tick pair.
        assert(real==10*rate && !hold && peak<.031);
        if(rate==45)assert(between==450 && !project && !retimed);
    }else{
        // A 2 -> 5 gap can exhaust one pair's bounded prediction.
        // Leave that slot untouched instead of feeding a projection back.
        assert(hold<=20 && peak<1.6);
    }
    std::printf("vector %d (0=variable) real %d retimed-A %d project-A %d synthetic-B %d holds %d peak %.6f\n",
                rate,real,retimed,project,between,hold,peak);
}

// An independent clock. A game internally paced at exactly 25 FPS
// advances by 3.6 periods every frame, even when it latches after
// alternately three and four display ticks. No future arrival or
// content time is passed to the scheduler. No frame-by-frame retiming
// of the reference is permitted when scoring the motion increments.
static void fractional(int rate){
    Clock c;
    int next=0, count=0, corrected=0;
    double prev=0, sum=0;
    const double period=90./rate;
    for(int t=0;t<1080;t++){
        const bool arrival=t==next;
        const int interval=t-c.f.anchor;
        // The current observation is installed after plan and adjust.
        float speed=arrival && interval>0 ? float(12.*period/interval):0.f;
        auto s=c.tick(t,arrival,true,speed);
        if(arrival)next=(++count*90+rate-1)/rate;
        double shown=(count-1)*period;
        if(s.phase==P::Project)shown+=period*F::horizon(s);
        if(s.phase==P::Bridge || s.phase==P::Settle)
            shown-=period*(1.-double(s.num)/s.den);
        if(s.phase==P::Carry)shown-=period;
        if(s.phase==P::Repeat)shown=prev;
        if(t>=180){
            double e=(shown-prev)-1.;
            sum+=e*e;
            corrected+=c.f.media.corrected;
            assert(shown>prev);
        }
        prev=shown;
    }
    const double rms=std::sqrt(sum/900);
    std::printf("vector %d source-paced RMS %.5f display ticks corrected %d/900\n",rate,rms,corrected);
    assert(rms<.01);
    if(90%rate)assert(corrected>850);
}

static Clock preProject() {
    Clock c;
    for(int t=0;t<15;t++)c.tick(t,t%4==0);
    assert(c.a.lag==2 && !c.f.due && c.p.ready());
    return c;
}

int main(){
    assert(KfgVector::enabled(90,45) && KfgVector::enabled(80,40));
    assert(!KfgVector::enabled(60,30) && !KfgVector::enabled(90,30));
    for(int rate:{20,25,27,30,35,40,45}){run(rate);fractional(rate);}
    run(0);
    for(int reason=0;reason<6;++reason){
        auto c=preProject();
        switch(reason){
            case 0:c.p.cut=true; break;
            case 1:c.p.quiet=true;break;
            case 2:c.p.mapped=false;break;
            case 3:--c.p.completed;break;
            case 4:c.f.warpSample(5100.,11111111);break;
            case 5:c.f.sample(9600.,11111111);break;
        }
        assert(c.tick(15,false).phase==P::Repeat);
        assert(c.a.fallback);
    }
    Clock radial;
    for(int t=0;t<16;t++){
        const bool real=t%4==0;
        auto raw=radial.tick(t,real);
        if(t==15)assert(raw.phase==P::Project);
        if(real && t){
            radial.p.x=radial.p.lx=0;
            radial.p.turn=false;
            radial.p.zoom=48.f-2*t;
        }
    }
    assert(radial.a.v.mode==2 && radial.a.inferred);
    auto c=preProject();
    // The projected right endpoint must already be prepared before
    // issuing B. Its consumption must not re-run the estimator.
    assert(c.a.nextSlot==16);
    const float prepared=c.a.next;
    auto s=c.tick(15,false);
    assert(c.a.next==prepared);
    assert(c.a.between && s.phase==P::Project);
    assert(c.a.nextSlot==16 && std::abs(2*F::horizon(s)-c.a.next)<.001f);
    auto stale=c;
    bool fresh=false;
    for(auto id:{stale.source-1,stale.source+1}){
        auto step=stale.a.plan(stale.f,16,id,90,false,false,stale.p,true,fresh);
        assert(step.phase==P::Repeat && stale.f.last==15);
    }
    assert(stale.tick(15,false).phase==P::Repeat);
    auto braked=c;
    s=braked.tick(16,false,true,12,.7f);
    assert(braked.a.assisted && F::horizon(s)>.25f && F::horizon(s)<.5f);
    auto stop=c;
    stop.tick(16,false,true,12,.2f);
    assert(stop.a.priorT>=c.a.priorT);
    const float endpoint=c.a.next;
    s=c.tick(16,false);
    assert(!c.a.between && s.phase==P::Project && F::horizon(s)==endpoint);
    assert(c.a.nextSlot<0 && c.a.evidence==c.source);
    assert(!c.tick(31,true).analyze && !c.a.started && c.a.v.dt==0);
    assert(c.tick(32,false).phase==P::Repeat);
    auto restart=preProject();
    restart.tick(15,false);
    restart.tick(16,true);
    assert(restart.a.nextSlot<0 && restart.a.priorT==0);
    auto pressure=preProject();
    for(int i=0;i<3;i++)pressure.f.warpSample(5100.,11111111);
    assert(pressure.f.cooldown);
    for(int t=15;t<=31;t++)assert(!pressure.tick(t,t%4==0,false).generated());
    assert(!pressure.f.cooldown && pressure.tick(32,true).analyze);
    Clock ramp;
    for(int t=0;t<15;t++)ramp.tick(t,t%4==0,true,18.f-t*.75f);
    const unsigned evaluations=ramp.a.inferred;
    ramp.tick(15,false);
    assert(ramp.a.inferred==evaluations);
    assert(ramp.a.inferred && ramp.a.u.dt && ramp.a.v.x==9.f);
    ramp.tick(16,true,true,-12);
    ramp.tick(17,false);
    assert(ramp.a.v.x<0 && !ramp.a.w.dt && !ramp.a.u.dt);
    std::puts("Vector timing, budget, source ownership and prediction checks passed");
}
