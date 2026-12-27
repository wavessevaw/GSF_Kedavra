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
    for(unsigned hz:{60u,80u,90u})run(hz);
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
