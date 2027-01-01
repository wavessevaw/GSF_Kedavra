// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_pair_clock.hpp"
#include "kfg_predict.h"
#include <cassert>
#include <cstdio>
using F=KfgForecast;
struct Rig {
    F f;KfgPairClock c;
    unsigned src=0,real=0,gen=0,repeat=0,overlap=0;
    int64_t shown=-1;
    F::Pair p{};
    void tick(int i,unsigned panel,bool arrival,bool count=true) {
        if(arrival)++src;
        auto d=c.plan(f,i,src,panel,arrival,src>1,p);
        if(d.right.id){
            assert(d.tick>shown && d.right.id<=src && d.right.tick<=i);
            shown=d.tick;
            if(d.generated()){
                assert(d.phase()>0 && d.phase()<1 && d.right.id==d.left.id+1);
                assert(d.left.id+2>=src && i-d.tick==int(f.delay));
                assert(d.immediate==(d.analyze && d.right.id==src));
                assert(d.right.tick-d.left.tick<=5);
                if(panel<=60)assert(d.right.tick-d.tick<=2);
                if(count){++gen;overlap+=arrival && d.right.id!=src;}
            }else{
                assert(d.tick==d.right.tick);
                if(count)++real;
            }
        }else if(count)++repeat;
        if(arrival)p={d.analyze,src,src,true,false,false,true,true,22.f,1.f,12.f,0.f};
        assert(!f.projects && f.projected<0);
    }
};
int main(){
    for(unsigned hz:{60,80,90}){
        for(unsigned rate:{20,22,25,26,27,28,29,30,35,40,45}){
            if(2*rate>hz)continue;
            Rig r;unsigned n=0,next=0;
            for(unsigned i=0;i<11*hz;i++){
                bool source=i==next;
                if(source)next=(++n*hz+rate-1)/rate;
                r.tick(i,hz,source,i>=hz);
            }
            assert(r.real==rate*10 && r.real+r.gen+r.repeat==10*hz);
            assert(!r.repeat);
            if(hz==90 && rate<=22) assert(r.f.delay==4);
            if(rate>=25 || hz<=80) assert(r.f.delay<=3);
            std::printf("fixed,%u,%u,%u,%u,%u,%u,%u\n",hz,rate,r.real,r.gen,r.repeat,r.f.projects,r.f.delay);
        }
    }
    {   // One stutter, two five-slot gaps, recovery at half rate.
        Rig r;
        for(int i=0;i<=18;i++){
            r.tick(i,90,i==0 || i==3 || i==8 || i==11 || i==16 || i==18);
            if(i>=3) assert(r.f.delay==unsigned(i==16 || i==17?4:3));
        }
        // Repeated tick, duplicate source and a long stall must not borrow a field.
        assert(!r.c.plan(r.f,18,r.src,90,false,true,r.p).right.id);
        auto d=r.c.plan(r.f,31,r.src+1,90,true,true,r.p);
        assert(!d.analyze && d.right.id==r.src+1 && !d.generated() && !r.f.delay);
        assert(!r.c.plan(r.f,32,r.src+1,90,false,true,r.p).generated());
    }
    // Include sources above the installed cap and below interpolation
    // range. No need for continuity there, but chronology is mandatory.
    unsigned scanned=0;
    for(unsigned hz:{60,80,90}){
        for(unsigned rate=1;rate<=90;rate++){
            Rig r;unsigned previous=0;
            for(unsigned tick=0;tick<5*hz;tick++){
                unsigned commits=tick*rate/hz;
                bool arrival=!tick || commits!=previous;
                previous=commits;
                r.tick(tick,hz,arrival);
                assert(r.f.delay<=(hz==60?2u:4u));
                if(r.f.span) assert(r.f.delay<=r.f.span+1);
            }
            assert(r.real+r.gen+r.repeat==5*hz);
            ++scanned;
        }
    }
    printf("1..90 FPS on 60/80/90 Hz: %u bounded chronological sweeps\n",scanned);
    unsigned overlaps=0,total=0;
    for(int bits=0;bits<65536;bits++){
        int next=0;
        Rig r;r.tick(0,90,true);
        for(int j=0;j<8;j++){
            int old=next;next+=2+((bits>>(2*j))&3);
            for(int t=old+1;t<=next;t++){
                r.tick(t,90,t==next);
                ++total;
            }
        }
        overlaps+=r.overlap;
    }
    assert(overlaps);
    printf("eight gaps of 2..5 slots: %u slots, %u previous pair draws at arrival\n",total,overlaps);
    Rig r;
    for(int t=0;t<=8;t++)r.tick(t,90,t%4==0);
    r.c.reachedEnd();
    auto holds=r.repeat,old=r.gen;
    for(int i=9;i<=11;i++)r.tick(i,90,false);
    assert(r.repeat==holds+3 && r.gen==old);
    r.tick(12,90,true);
    r.p.cut=true;
    auto n=r.gen;
    for(int i=13;i<=15;i++)r.tick(i,90,false);
    assert(n==r.gen);
    for(int i=0;i<3;i++)r.f.warpSample(5100.,11111111);
    assert(r.f.cooldown);
    for(int i=16;i<32;i++)r.tick(i,90,i%4==0);
    assert(n==r.gen);
    // Oracle uses only a completed historical pair and current real colour.
    for(int fmt:{KFG_TRANSFER_SDR,KFG_TRANSFER_SCRGB,KFG_TRANSFER_PQ}){
        kfg_tuning tune=kfg_default_tuning();tune.camera_ratio=1;tune.transfer=fmt;
        kfg_plan q{};
        kfg_interpolate_analyze(&q,1280,800,0,1,2,true,0,&tune);
        unsigned oracle=0;
        for(unsigned i=0;i<q.n;i++){
            auto &x=q.pass[i];
            assert(x.dst.role!=KFG_ROLE_SELECT && x.shader!=KFG_SHADER_WARP);
            if(x.shader==KFG_SHADER_SELECT)assert(x.params.flags&KFG_FLAG_PAIR);
            if(x.params.flags&KFG_FLAG_ORACLE)++oracle;
        }
        assert(oracle==(fmt==KFG_TRANSFER_SDR));
        kfg_suspend_oracle(&q);
        for(unsigned i=0;i<q.n;i++)assert(!(q.pass[i].params.flags&KFG_FLAG_ORACLE));
        for(unsigned gap=2;gap<=5;gap++)for(unsigned j=1;j<gap;j++){
            kfg_pair_draw(&q,1280,800,0,1,float(j)/gap,fmt,.06f,gap,0);
            auto &x=q.pass[0];
            assert(q.n==1 && x.shader==KFG_SHADER_WARP && kfg_warp_variant(&x.params)==7);
            assert(x.params.t>0 && x.params.t<1 && !(x.params.flags&(KFG_FLAG_EXPOSE_REAL|KFG_FLAG_BRIDGE)));
            if(fmt!=KFG_TRANSFER_SDR)assert(!x.params.cut_threshold && !x.params.radius);
        }
    }
}
