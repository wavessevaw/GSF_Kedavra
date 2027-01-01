// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_continuum.hpp"
#include <cstdlib>
#include "kfg_intent.hpp"
#include <cassert>
#include <cstdio>
static KfgForecast fc;
static KfgPairClock clock_;
static KfgIntent intent;
static KfgContinuum cv;
extern "C" char plan_pair(int tick,unsigned hz,unsigned count,int arrival,int valid,
                            const float *st,const float *pad,unsigned *a,unsigned *b,
                            float *phase,float *shift,unsigned *delay,int *solve,int *immediate){
    uint64_t dt=1000000000ull/hz;
    auto time=[dt](int64_t tick){return (tick+1000)*dt;};
    KfgForecast::Pair p{};
    p.valid=valid;p.mapped=true;p.seq=p.completed=fc.id;
    p.quiet=st[3]==0;p.cut=st[0]==1;
    p.x=st[6];p.y=st[7];p.lx=st[20];p.ly=st[21];
    p.turn=std::max(std::abs(p.lx),std::abs(p.ly))>=2;
    p.zoom=st[12];p.spin=st[14];
    if(pad){
        intent.sample(time(tick),{{pad[0],pad[1],pad[2],pad[3]},pad[4],pad[5]});
        if(valid)intent.observe(time(fc.anchor-fc.span),time(fc.anchor),
           p.x,p.y,p.lx,p.ly,p.cut,p.quiet,st[4],st[5],p.zoom,p.spin);
    }
    auto d=clock_.plan(fc,tick,count,hz,arrival,count>1,p);
    // Controlled timestamp fixture. The laboratory has no physical deadlines.
    static const char *path=std::getenv("KFG_REPLAY_SIGNAL_NS");
    static FILE *times=path?std::fopen(path,"r"):nullptr;
    uint64_t stamp=0;
    if(path){
        if(arrival){
            unsigned long long ns;
            if(!times || std::fscanf(times,"%llu",&ns)!=1)std::abort();
            stamp=ns;
        }
        cv.apply(clock_,d,fc,tick,hz,arrival,p,stamp,time(tick),dt,true);
        if(d.subphase>0)std::fprintf(stderr,"ADJUST %d %.8f\n",tick,d.subphase);
    }
    *solve=d.analyze;*immediate=d.immediate;*delay=fc.delay;
    *phase=d.phase();*shift=0;
    if(!d.right.id)return 'R';
    *b=(d.right.id-1)%3;
    if(!d.generated())return d.right.id==count?'N':'C';
    *a=(d.left.id-1)%3;
    if(!d.immediate && (p.turn||p.radial()) && !p.cut && !p.quiet && valid)
        *shift=intent.pairShift(time(d.left.tick),time(d.right.tick),*phase);
    assert(*phase+*shift>0 && *phase+*shift<1 && d.right.id<=count);
    assert(d.tick==tick-int(fc.delay) && d.left.id+1==d.right.id);
    std::fprintf(stderr,"PAIR %d %llu %llu %lld %lld %.6f\n",tick,
        (unsigned long long)d.left.id,(unsigned long long)d.right.id,
        (long long)d.left.tick,(long long)d.right.tick,*shift);
    return d.immediate?'B':'S';
}
