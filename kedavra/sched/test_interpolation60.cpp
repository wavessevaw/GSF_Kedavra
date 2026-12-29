// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_forecast.hpp"
#include "kfg_predict.h"
#include <cassert>
#include <cstdio>
using F=KfgForecast;
using P=F::Phase;

static F::Pair moving(unsigned id) {
    return {true,id,id,true,false,false,true,true,18,0,12,0};
}

// Compare the actual aligned step against an independent reconstruction
// of the real-frame timestamps, including the tail after the final arrival.
static void timeline(unsigned pattern, unsigned cap) {
    F f{};
    int at[13]={};
    for(int i=1;i<=12;++i)at[i]=at[i-1]+2+((pattern>>(i-1))&1);
    unsigned id=0;
    for(int t=0;t<=at[12]+8;++t){
        bool arrive=id<13 && at[id]==t;
        auto pair=moving(id);
        auto raw=arrive?f.arrive(++id,t,cap,60,t!=0,pair):f.held(id,t,cap,60,pair);
        auto s=f.align(raw,pair,arrive,true);
        assert(f.pairOnly && !f.motion.fixed && s.phase!=P::Project);
        assert(s.analyze==(arrive && t>0));
        assert(f.held(id,t,cap,60,pair).phase==P::Repeat);
        if(t==0){assert(s.phase==P::Native);continue;}
        if(t<=2 || t>at[12]+2){assert(s.phase==P::Repeat);continue;}
        const int time=t-2;
        unsigned l=0;
        while(l<12 && at[l+1]<=time)++l;
        if(at[l]==time){
            assert(s.phase==(arrive?P::Carry:P::Native));
            assert(id==(l+1+unsigned(arrive)));
        }else{
            assert(id==l+2 && s.phase==(arrive?P::Bridge:P::Settle));
            assert(int(s.num)==time-at[l] && int(s.den)==at[l+1]-at[l]);
        }
    }
}

static void faults() {
    for(int gap=1;gap<=12;++gap)for(int mode=0;mode<=5;++mode){
        F f{};
        auto p=moving(2);
        f.arrive(1,0,30,60,false,{});
        if(mode==1)p.cut=true;
        if(mode==2)p.quiet=true;
        if(mode==3)p.mapped=false;
        if(mode==4)f.cooldown=2;
        int n=0;
        for(int t=1;t<=gap+9;++t){
            auto s=t==gap?f.arrive(2,t,30,60,mode!=5,{}):f.held(t<gap?1:2,t,30,60,p);
            if(!s.generated())continue;
            assert(gap>=2 && gap<=5 && t>=gap && t<=gap+1 && mode<4);
            assert(s.phase==P::Bridge || (s.phase==P::Settle && !mode));
            assert(s.num>0 && s.num<s.den);
            ++n;
        }
        assert(n<=2);
        if(!mode)assert(n==(gap==2?1:gap>=3 && gap<=5?2:0));
    }
    F f{};
    f.arrive(1,0,45,90,false,{});
    f.arrive(2,2,45,90,true,{});
    assert(f.held(2,3,30,60,moving(2)).phase==P::Repeat);
    assert(f.arrive(3,4,30,60,true,moving(2)).phase==P::Native);
    f.arrive(4,6,30,60,true,moving(3));
    assert(f.due && f.pairOnly);
    assert(f.held(4,7,40,80,moving(4)).phase==P::Repeat);
    assert(!f.due && !f.pairOnly);
}

static void plans() {
    for(unsigned a=0;a<3;++a){
        unsigned b=(a+1)%3, spare=(a+2)%3;
        kfg_plan p{};
        auto tune=kfg_default_tuning();
        kfg_interpolate_analyze(&p,1280,800,a,b,spare,1,0,&tune);
        unsigned count=0;
        assert(p.n<=KFG_MAX_PASSES);
        for(unsigned i=0;i<p.n;++i){
            auto &x=p.pass[i];
            assert(x.shader!=KFG_SHADER_WARP);
            if(x.shader!=KFG_SHADER_SELECT)continue;
            assert(x.params.flags&KFG_FLAG_PAIR);
            assert(x.params.flags&KFG_FLAG_VARIABLE_INTERVAL);
            assert(x.dst.role==KFG_ROLE_PAIR_SELECT && x.dst.ring==(count==1?spare:b));
            if(count)assert(x.slots[2].role==KFG_ROLE_PAIR_SELECT &&
                            x.slots[2].ring==(count==1?b:spare));
            ++count;
        }
        assert(count==3);
        for(int transfer:{KFG_TRANSFER_PQ,KFG_TRANSFER_SCRGB}){
            kfg_interpolate_generate(&p,1280,800,a,b,.5f,transfer);
            assert(p.n==1 && p.pass[0].nslots==4);
            assert(p.pass[0].params.flags==(KFG_FLAG_PAIR|kfg_transfer_flags(transfer)));
        }
        for(float fraction:{1.f/3,.5f,2.f/3}){
            kfg_interpolate_generate(&p,1280,800,a,b,fraction,KFG_TRANSFER_SDR);
            auto &x=p.pass[0];
            assert(p.n==1 && x.shader==KFG_SHADER_WARP);
            assert(x.params.flags==(KFG_FLAG_PAIR|KFG_FLAG_VARIABLE_INTERVAL) && x.params.t==fraction);
            assert(kfg_warp_variant(&x.params)==7);
            assert(x.nslots==5 && x.slots[4].role==KFG_ROLE_FLOW &&
                   x.slots[4].ring==b && x.slots[4].level==2);
            assert(x.slots[0].ring==a && x.slots[1].ring==b);
            assert(x.slots[2].role==KFG_ROLE_PAIR_SELECT && x.slots[2].ring==b);
        }
    }
}

int main() {
    for(unsigned cap:{0u,20u,30u,45u})for(unsigned i=0;i<4096;++i)timeline(i,cap);
    faults();
    plans();
    puts("60 Hz: 16384 mixed timelines, faults, mode transitions and ring plans passed.");
}
