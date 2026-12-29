// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include "kfg_forecast.hpp"
#include "kfg_display.hpp"
using F=KfgForecast;
using P=F::Phase;
const F::Pair good{true,1,1,true,false,false};
int main(){
    {
        constexpr uint64_t dt=11111111;
        KfgDisplay d;
        assert(!d.observe(dt,dt,0xffffffffu).regular);
        assert(d.observe(2*dt,dt,0).regular);
        auto miss=d.observe(4*dt,dt,2);
        assert(!miss.regular && miss.missed==1);
        assert(d.observe(37*dt,dt,35).missed==32);
        assert(!d.observe(38*dt,dt,37).regular);
        assert(!d.observe(39*dt,dt+1,38).regular);
        assert(!d.observe(39*dt,dt+1,39).regular);
    }
    {
        F x;
        x.arrive(1,0,45,90,false,{});
        x.arrive(2,2,45,90,true,{});
        auto late=good;
        late.completed=0;
        auto b=x.arrive(3,4,45,90,true,late);
        assert(b.phase==P::Bridge && x.queuedBridges==1 && x.late==1);
        assert(x.held(3,5,45,90,late).phase==P::Native);
        assert(x.held(3,6,45,90,late).phase==P::Repeat);
        assert(!x.projects);
        // No-submission must never be treated as an ordered bridge.
        late.seq=0;
        assert(x.arrive(4,7,45,90,true,late).phase==P::Native);
        x.displayPressure(4);
        assert(x.shutterPause==12);
        for(unsigned i=0;i<12;++i)x.displayPressure(4);
        assert(!x.shutterPause);
    }
    for(unsigned cap:{24u,30u,35u,40u,45u}){
        F f;
        unsigned real=0,gen=0,repeat=0;
        uint64_t id=0;
        for(int i=0;i<5400;++i){
            bool fresh=(i==0 || i*cap/90!=(i-1)*cap/90);
            auto step=fresh?f.arrive(++id,i,cap,90,i!=0,i*cap/90>=2?good:F::Pair{}):
                            f.held(id,i,cap,90,good);
            if(step.generated()){
                assert(step.num>0 && step.num<step.den);
                if(step.phase==P::Project)assert(3*step.num<=2*step.den);
                ++gen;
            }else if(step.phase==P::Native || step.phase==P::Carry)++real;
            else ++repeat;
            assert(f.held(id,i,cap,90,good).phase==P::Repeat);
        }
        printf("90Hz cap=%u real=%u gen=%u repeat=%u bridge=%llu settle=%llu project=%llu\n",
            cap,real,gen,repeat,(unsigned long long)f.bridges,(unsigned long long)f.settles,(unsigned long long)f.projects);
        assert(real+unsigned(f.due)==60*cap && gen+real>=5394 && gen+real+repeat==5400);
        if(cap==30 || cap==45)assert(!f.projects);
    }
    {
        F x;
        assert(!x.headroom(0,200,11111111) && !x.headroom(1500,1100,11111111));
        assert(x.headroom(1000,1000,11111111));
        x.cost(true,2600,11111111);
        assert(x.headroom(1000,2600,11111111));
        x.cost(true,3200,11111111);
        x.cost(false,700,11111111);
        assert(!x.headroom(1000,700,11111111));
        for(int i=0;i<90;++i)x.displayPressure(0);
        assert(x.headroom(1000,700,11111111));
    }
    for(unsigned hz : {60u,90u}){
        unsigned cap=hz/2;
        F x;
        unsigned fresh=0,generated=0,repeat=0;
        for(unsigned t=0;t<hz*60;++t){
            auto s=t%2?x.held(fresh,t,cap,hz,good):
                       x.arrive(++fresh,t,cap,hz,t!=0,t>=4?good:F::Pair{});
            if(s.generated()){assert(s.num*2==s.den);++generated;}
            repeat+=s.phase==P::Repeat;
            if(t>=4){
                if(hz==60)assert(s.phase==(t%2?P::Settle:P::Carry));
                else assert(s.phase==(t%2?P::Native:P::Bridge));
            }
        }
        assert(repeat==2 && generated==fresh-(hz==60?1:2) && !x.projects && !x.expired);
        printf("%u Hz x2 sources=%u interpolations=%u startup_holds=%u\n",hz,fresh,generated,repeat);
        if(hz==60){
            assert(!x.currentPair(hz*60,cap,hz,good));
            assert(x.held(fresh,hz*60,cap,hz,good).phase==P::Native);
            for(unsigned tick=1;tick<=6;++tick)
                assert(x.held(fresh,hz*60+tick,cap,hz,good).phase==P::Repeat);
            continue;
        }
        assert(x.currentPair(hz*60,cap,hz,good));
        x.displayPressure(1);
        assert(!x.currentPair(hz*60,cap,hz,good));
        for(int variant=0;variant<7;++variant){
            F y;
            F::Pair a{true,1,1,true,false,false,true,true,18,0,12,0};
            auto b=a;b.seq=b.completed=2;
            y.arrive(1,0,cap,hz,false,{});
            y.arrive(2,2,cap,hz,true,{});
            y.arrive(3,4,cap,hz,true,a);
            y.held(3,5,cap,hz,b);
            if(variant==1)b.x=-16;
            if(variant==2)b.lx=9;
            if(variant==3)b.seq=1;
            if(variant==4)y.displayPressure(2);
            if(variant==5)b.completed=1;
            if(variant==6)b.cut=true;
            auto p=y.held(3,6,cap,hz,b);
            if(variant<5)assert(p.phase==P::Project && p.ratio==.5f);
            else assert(p.phase==P::Repeat);
            y.retime(p,0);
            auto next=y.held(3,7,cap,hz,b);
            if(!variant){
                assert(next.phase==P::Project && next.ratio==.85f);
                float brake=y.retime(next,-.9f);
                assert(next.ratio*(1+brake)>=.49999f && brake<0);
            }else assert(next.phase==P::Repeat);
        }
    }
    F f;
    assert(!f.arrive(1,0,30,90,false,{}).analyze);
    assert(f.arrive(2,3,30,90,true,{}).phase==P::Native);
    assert(f.arrive(3,6,30,90,true,good).phase==P::Bridge);
    assert(f.held(3,7,30,90,good).phase==P::Settle);
    assert(f.held(3,8,30,90,good).phase==P::Native);
    assert(f.held(3,9,30,90,good).phase==P::Project);
    assert(f.held(3,10,30,90,good).phase==P::Project);
    assert(f.held(3,11,30,90,good).phase==P::Repeat);
    assert(f.arrive(4,12,30,90,true,good).phase==P::Native);
    assert(f.arrive(5,15,30,90,true,good).phase==P::Native);
    auto late=good;late.completed=0;
    auto cut=good;cut.cut=true;
    auto quiet=good;quiet.quiet=true;
    assert(f.arrive(6,18,30,90,true,good).phase==P::Bridge);
    assert(f.held(6,19,30,90,late).phase==P::Settle && f.queued==1);
    assert(f.held(6,20,30,90,good).phase==P::Native);
    assert(f.arrive(7,21,30,90,true,cut).phase==P::Native);
    assert(f.arrive(8,24,30,90,true,quiet).phase==P::Native);
    assert(f.arrive(9,27,30,90,true,good).phase==P::Bridge);
    assert(f.arrive(10,28,30,90,true,good).phase==P::Carry && f.expired==0);
    assert(f.held(10,29,30,90,good).phase==P::Native);
    assert(f.held(9,29,30,90,good).phase==P::Repeat);
    for(int i=1;i<=3;i++)
        assert(f.arrive(10+i,28+3*i,30,90,true,late).phase==P::Native);
    assert(f.cooldown==4);
    for(int i=1;i<=4;i++)assert(!f.arrive(13+i,37+3*i,30,90,true,good).analyze);
    assert(f.arrive(18,52,30,90,true,{}).analyze);
    // Fail closed on missing submission, no mapped stats or overload.
    for(int k=0;k<3;++k){
        F clock;
        clock.arrive(1,0,30,90,false,{});
        clock.arrive(2,3,30,90,true,{});
        assert(clock.arrive(3,6,30,90,true,good).phase==P::Bridge);
        auto missing=late;
        if(k==0)missing.seq=0;
        if(k==1)missing.mapped=false;
        if(k==2)clock.sample(9000.,11111111);
        assert(clock.held(3,7,30,90,missing).phase==P::Native);
        assert(!clock.queued);
    }
    // Low-rate input must neither grow the queue nor trust the cap
    // for the displacement of the last real pair. Simulate 3..5 slots.
    for(unsigned span : {3u,4u,5u}) {
        F x;
        x.arrive(1,0,30,90,false,{});
        x.arrive(2,span,30,90,true,{});
        int t=2*span;
        auto b=x.arrive(3,t,30,90,true,good);
        assert(b.phase==P::Bridge && x.delay==2 && x.longPair(b,90)==(span>3));
        auto settle=x.held(3,t+1,30,90,good);
        assert(settle.phase==P::Settle && x.longPair(settle,90)==(span>3));
        assert(x.held(3,t+2,30,90,good).phase==P::Native);
        for(unsigned age : {3u,4u}){
            auto p=x.held(3,t+age,30,90,good);
            assert(p.phase==P::Project && x.longPair(p,90));
            assert(p.ratio==float(age-2)/std::max(span,age) && p.ratio<=.5f);
            assert(p.num==age-2 && p.den==age+1);
            assert(x.held(3,t+age,30,90,good).phase==P::Repeat);
        }
        assert(x.held(3,t+5,30,90,good).phase==P::Repeat);
        assert(x.projects==2 && !x.expired && !x.due);
    }
    // A missed 45 Hz deadline must not automatically open an extra
    // extrapolation slot. Require a completed, moving perspective fit.
    for(unsigned span : {3u,4u,5u})for(int kind=0;kind<8;++kind) {
        F x;
        x.arrive(1,0,45,90,false,{});
        x.arrive(2,span,45,90,true,{});
        auto b=x.arrive(3,2*span,45,90,true,good);
        assert(b.phase==P::Bridge && x.delay==1);
        assert(x.held(3,2*span+1,45,90,good).phase==P::Native);
        auto pair=good;
        pair.turn=kind!=1;
        if(kind==2)pair.completed=0;
        if(kind==3)pair.cut=true;
        if(kind==4)pair.quiet=true;
        if(kind==5)pair.mapped=false;
        if(kind==6)x.warpSample(4900.,11111111);
        if(kind==7)x.sample(9200.,11111111);
        auto first=x.held(3,2*span+2,45,90,pair);
        auto second=x.held(3,2*span+3,45,90,pair);
        if(kind==0) {
            assert(first.phase==P::Project && first.num==1 && first.den==span);
            assert(second.phase==P::Project && second.num==2 && second.den==std::max(4u,span));
        } else assert(second.phase==P::Repeat);
        assert(x.held(3,2*span+4,45,90,pair).phase==P::Repeat);
    }
    // A real 45 cap with *measured* native rates around 20-30.
    // Once primed, use the completed pair one more time. One isolated
    // miss or an alternating 2/3 cadence must not increase delay.
    for(unsigned span: {3u,4u,5u}){
        F x;
        x.arrive(1,0,45,90,false,{});
        for(unsigned id=2;id<=7;++id){
            unsigned t=(id-1)*span;
            auto b=x.arrive(id,t,45,90,true,good);
            if(id<4)assert(x.delay==1);
            else assert(b.phase==P::Bridge && x.delay==2 && b.num==span-2);
            for(unsigned k=1;k<span;++k){
                auto step=x.held(id,t+k,45,90,good);
                if(id<4)continue;
                if(k==1)assert(step.phase==P::Settle && step.num==span-1);
                if(k==2)assert(step.phase==P::Native);
                if(k>2)assert(step.phase==P::Project && step.num==k-2);
            }
        }
        auto t=6*span+2;
        assert(x.arrive(8,t,45,90,true,good).phase==P::Bridge && x.delay==1);
        assert(x.held(8,t+1,45,90,good).phase==P::Native);
        assert(!x.expired);
        x.reset();
        assert(!x.sustained);
    }
    {
        F x;
        x.arrive(1,0,45,90,false,{});
        for(unsigned i=1;i<=3;i++){
            x.arrive(i+1,i*4,45,90,true,good);
            x.held(i+1,i*4+1,45,90,good);
        }
        assert(x.due && x.delay==2);
        assert(x.arrive(5,14,45,90,true,good).phase==P::Carry);
        assert(x.delay==1 && x.held(5,15,45,90,good).phase==P::Native);
        assert(!x.expired);
    }
    // A rotating camera must keep advancing at the one-to-two slot
    // delay change, with no change to the actual presentation deadlines.
    for(unsigned span: {3u,4u,5u}){
        F x;
        auto fit=good;
        fit.turn=true;
        x.arrive(1,0,45,90,false,{});
        for(unsigned id=2;id<=5;++id){
            unsigned t=(id-1)*span;
            auto b=x.arrive(id,t,45,90,true,id==2?F::Pair{}:fit);
            for(unsigned k=1;k<span;++k){
                auto step=x.held(id,t+k,45,90,fit);
                if(id<4)continue;
                assert(b.phase==P::Bridge && x.delay==2);
                // A five-slot interval had a real hold, so the first
                // interpolated position is already a fresh instant.
                if(k==1){
                    assert(step.phase==P::Settle);
                    if(id==4 && span<5){
                        assert(b.den==30*span && b.num==30*span-40);
                        assert(step.den==30*span && step.num==30*span-20);
                    }else assert(b.num==span-2 && b.den==span);
                }
                if(k==2)assert(step.phase==P::Native);
            }
        }
        x.reset();
        assert(!x.residual && !x.reached && x.projected<0);
    }
    {
        F x;
        x.arrive(1,0,45,90,false,{});
        x.arrive(2,2,45,90,true,{});
        x.arrive(3,4,45,90,true,good);
        assert(x.held(3,5,45,90,good).phase==P::Native);
        auto p=x.held(3,6,45,90,good);
        assert(p.phase==P::Project && p.num==1 && p.den==3 && p.ratio==.5f);
        assert(x.held(3,7,45,90,good).phase==P::Repeat);
    }
    // A two-slot on-time pair inside a late turn used to retire
    // both ticks in one jump, followed by holds on the next miss.
    {
        F x;
        auto fit=good;
        fit.turn=fit.fast=true;
        const int slots[]={0,2,5,9,12,14,16,20,25};
        unsigned next=0;
        double pos=0,previous=0;
        for(int i=0;i<=25;++i){
            bool fresh=next<sizeof(slots)/sizeof(slots[0]) && i==slots[next];
            auto before=x.anchor;
            auto b=fresh?x.arrive(next+1,i,45,90,next!=0,next>=2?fit:F::Pair{}):
                         x.held(next,i,45,90,fit);
            if(fresh)++next;
            if(i<5)continue;
            if(i==5)assert(x.delay==1);
            if(i>=9)assert(x.delay==2);
            if(i==14 || i==16)assert(b.phase==P::Carry);
            if(i==15 || i==17)assert(b.phase==P::Settle);
            assert(b.phase!=P::Repeat);
            if(b.phase==P::Carry)pos=double(before);
            else if(b.phase==P::Native)pos=double(x.anchor);
            else if(b.phase==P::Project)pos=x.anchor+x.span*double(b.ratio);
            else pos=x.anchor-x.span*(1.-double(b.num)/b.den);
            if(i>5)assert(pos>previous && pos<=previous+1.25);
            previous=pos;
        }
        assert(x.aperture(fit,90) && !x.aperture(fit,60) && !x.aperture(fit,50));
        auto invalid=fit;
        invalid.completed=0;
        assert(!x.aperture(invalid,90));
        invalid=fit;invalid.cut=true;
        assert(!x.aperture(invalid,90));
        x.warpSample(4800.,11111111);
        assert(!x.aperture(fit,90));
        x.reset();
        assert(!x.slip && !x.aperture(fit,90));
    }
    // A long unpredictable interval after a 2-slot carry must neither
    // extrapolate beyond half a pair nor use one large catch-up step.
    for(unsigned old: {2u,3u,4u,5u}){
        for(unsigned gap: {3u,4u,5u}){
            F x;
            auto pan=good;
            pan.turn=true;
            const unsigned times[]={0,3,6,9,9+old,9+old+gap,12+old+gap};
            unsigned k=0;
            double prior=0;
            for(unsigned t=0;t<times[6];++t){
                auto before=x.anchor;
                auto s=t==times[k]?x.arrive(k+1,t,45,90,k>0,k>=2?pan:F::Pair{}):
                                    x.held(k,t,45,90,pan);
                if(t==times[k])++k;
                if(t<times[4]+2)continue;
                assert(s.phase!=P::Repeat);
                double pos=x.anchor;
                if(s.phase==P::Carry)pos=before;
                if(s.phase==P::Project){
                    assert(s.ratio<=.5f);
                    pos+=x.span*double(s.ratio);
                }else if(s.generated())pos-=x.span*(1.-double(s.num)/s.den);
                if(t>times[4]+2)assert(pos>prior+.29 && pos<prior+1.334);
                if(t==times[5]+2)assert(pos==times[5]);
                prior=pos;
            }
        }
    }
    f.reset();
    assert(f.held(18,53,30,90,good).phase==P::Repeat);
    for(int i=0;i<3;i++)f.sample(9000.,11111111);
    assert(f.cooldown==4);
}
