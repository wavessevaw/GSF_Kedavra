// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_forecast.hpp"
#include "kfg_intent.hpp"
#include <cassert>
#include <cstdio>

using F=KfgForecast;
using P=F::Phase;
static F::Pair pan(unsigned n, unsigned span) {
    return {true,n,n,true,false,false,true,true,9.f*span,0,6.f*span,0};
}
static void fractional(unsigned hz) {
    // 32/80 and 36/90. Equal camera displacement per source
    // arrives on alternating 2- and 3-tick intervals.
    F warm;
    unsigned src=0;
    const unsigned cap=hz/2;
    for(unsigned t=0;t<80;t++){
        auto p=src>=2?pan(src,3):F::Pair{};
        bool arrival=t==src*5/2;
        auto raw=arrival?warm.arrive(++src,t,cap,hz,t!=0,p):warm.held(src,t,cap,hz,p);
        auto out=warm.align(raw,p,arrival,true);
        if(out.phase==P::Project)warm.retime(out,0);
    }
    assert(warm.media.active && warm.motion.fixed==2 && !warm.due);
    auto prior=pan(src,3);
    // A one-poll delay at the long interval may retain the timing,
    // but must not authenticate an unfinished pair or project it.
    {
        F f=warm;
        auto p=prior;
        --p.completed;
        auto raw=f.arrive(src+1,80,cap,hz,true,p);
        auto out=f.align(raw,p,true,true);
        assert(f.delay==2 && f.motion.fixed==2 && f.motion.coast==1);
        assert(out.phase==P::Bridge && out.num==1 && out.den==3);
        assert(!f.media.active && !f.motion.verified && !f.allowLead(p,hz));
        auto next=pan(src+1,3);
        assert(f.held(src+1,81,cap,hz,next).phase==P::Settle);
        assert(f.held(src+1,82,cap,hz,next).phase==P::Native);
        --next.completed;
        f.arrive(src+2,83,cap,hz,true,next);
        assert(!f.motion.fixed); // no second long coast without a fresh lock
    }
    for(bool arrivalNoise:{false,true}){
        F f=warm;
        auto p=prior;
        if(arrivalNoise)p.x*=1.08f;
        auto raw=f.arrive(src+1,80,cap,hz,true,p);
        auto bridge=f.align(raw,p,true,true);
        assert(bridge.phase==P::Bridge && f.media.corrected);
        auto next=pan(src+1,3);
        next.x*=1.08f;
        auto held=f.held(src+1,81,cap,hz,next);
        auto settle=f.align(held,next,false,true);
        assert(settle.phase==P::Settle && f.media.corrected);
        assert(settle.num*bridge.den>bridge.num*settle.den);
    }
    for(unsigned i=0;i<6;i++){
        F f=warm;
        auto p=prior;
        if(i==0)p.cut=true;
        if(i==1){p.x*=-1;p.lx*=-1;}
        if(i==2)p.x*=1.17f;
        if(i==3)f.slowWarp=1;
        if(i==4){p.x*=1.08f;f.media.active=false;}
        auto raw=f.arrive(src+1,80,cap,hz,true,p);
        f.align(raw,p,true,i!=5);
        assert(!f.media.active && !f.media.corrected);
    }
}
static void run(unsigned hz) {
    F f;
    const unsigned cap=hz/2;
    unsigned src=0;
    for(unsigned tick=0;tick<200;tick++){
        auto cur=src>=2?pan(src,2):F::Pair{};
        auto p=tick%2?f.held(src,tick,cap,hz,cur):f.arrive(++src,tick,cap,hz,tick!=0,cur);
        if(tick>3){
            assert(f.delay==1 && f.motion.fixed==1);
            assert(p.phase==(tick%2?P::Native:P::Bridge));
        }
    }
    assert(!f.projects && !f.expired && f.locks==1);
    assert(f.allowLead(pan(src,2),hz)==(hz>60));
    auto p=f.held(src,200,cap,hz,pan(src,2));
    assert(p.phase==P::Project);
    f.retime(p,0);
    auto q=f.held(src,201,cap,hz,pan(src,2));
    assert(q.phase==P::Project && q.ratio>.90f && q.ratio<1.f);
    f.retime(q,0);
    auto b=f.arrive(src+1,202,cap,hz,true,pan(src,2));
    assert(b.phase==P::Bridge && f.delay==1);
    f.held(src+1,203,cap,hz,pan(src+1,4));
    assert(f.validated==1 && !f.rejected && f.motion.verified);
    auto r=f.held(src+1,204,cap,hz,pan(src+1,4));
    assert(r.phase==P::Project);
    f.retime(r,0);
    f.arrive(src+2,205,cap,hz,true,pan(src+1,4));
    auto reversal=pan(src+2,3);
    reversal.x*=-1;reversal.lx*=-1;
    f.held(src+2,206,cap,hz,reversal);
    assert(f.validated==2 && f.rejected==1 && f.motion.loss);
    assert(!f.allowLead(reversal,hz));
    f.reset();
    assert(!f.motion.fixed && !f.motion.awaiting && !f.motion.loss);
    src=0;
    for(unsigned t=0;t<45;t++){
        auto m=src>1?pan(src,3):F::Pair{};
        auto step=t%3?f.held(src,t,cap,hz,m):f.arrive(++src,t,cap,hz,t!=0,m);
        if(t>=6){
            assert(f.delay==2 && f.motion.fixed==2);
            assert(step.phase==(t%3==0?P::Bridge:t%3==1?P::Settle:P::Native));
        }
    }
}
int main(){
    // 60 Hz runs the endpoint-only interpolation clock in test_interpolation60.
    for(unsigned hz:{80u,90u}){run(hz);fractional(hz);}
    KfgIntent p;
    constexpr uint64_t dt=11111111;
    auto at=[](unsigned t){return (1000+t)*dt;};
    for(unsigned i=0;i<20;i++){
        p.sample(at(i),{{.8f,0,0,0},0,0});
        if(i>=2 && !(i%2))p.observe(at(i-2),at(i),18,0,12,0,false,false,-18,0);
        auto v=p.cameraLead(at(i),dt,true,2);
        if(i<4)assert(!v);
        assert(v>=0 && v<=.26f);
    }
    assert(p.lead>.17f && p.lead<=.26f && p.leadSamples);
    p.sample(at(20),{{0,0,0,0},0,0});
    assert(p.cameraLead(at(20),dt,true,2)==0);
    p.sample(at(21),{{-.8f,0,0,0},0,0});
    assert(p.cameraLead(at(21),dt,true,2)==0);
    p.sample(at(22),{{.8f,0,0,0},1,0});
    assert(p.cameraLead(at(22),dt,true,2)==0);
    assert(p.cameraLead(at(100),dt,true,1)==0);
    puts("Eclipse 2: lock, validation, projection and input guard checks passed");
}
