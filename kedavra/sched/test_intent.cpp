// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_pad.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>

using M=KfgIntent;
using Pad=M::Pad;
constexpr uint64_t dt=M::lagStep;
static uint64_t at(int i){return (1000+i)*dt;}
static float stick(int i){
    return i<0?0.f:i>=88?.75f:.75f*std::sin(.13f*i)+.19f*std::sin(.31f*i);
}
// The rendered displacement is an integral of delayed controls. Samples are
// fed in order, and each visual pair is learned once, even across three holds.
static M train(int axis,int delay,bool square,bool invert,bool duplicate=false){
    M m;
    for(int i=0;i<=120;++i){
        Pad p;
        p.axis[axis]=stick(i);
        if(duplicate)p.axis[axis^2]=stick(i);
        m.sample(at(i),p);
        if(i==0 || i%4)continue;
        float motion=0;
        for(int j=i-4-delay;j<i-delay;++j){
            float v=stick(j);
            if(std::abs(v)<.075f)v=0;
            motion+=v*(square?std::abs(v):1.f)*(invert?-12.f:12.f);
        }
        float x=axis%2?0.f:motion,y=axis%2?motion:0.f;
        for(int j=0;j<3;j++)
            m.observe(at(i-4),at(i),x,y,x*.6f,y*.6f,false,false);
    }
    assert(m.trained<=30);
    return m;
}
int main(){
    for(int axis=0;axis<4;++axis)for(int lag:{0,2,5,8})for(bool square:{false,true}){
        auto m=train(axis,lag,square,axis%2);
        assert(m.use.confidence>.94f && m.use.lag==lag && m.use.axis==axis);
        assert(m.use.curve==int(square));
        assert(m.correction(at(116),at(120),.25f,true)==0); // no change or in future
    }
    assert(train(0,2,false,false,true).use.confidence==0);
    auto m=train(0,2,false,false);
    Pad p; // release actually reaches the last endpoint
    m.sample(at(121),p);
    m.sample(at(122),p);
    m.sample(at(123),p);
    assert(m.correction(at(116),at(120),.25f,true)==0); // release not yet visible
    auto early=train(0,0,false,false);
    early.sample(at(121),p);
    early.sample(at(122),p);
    assert(early.correction(at(116),at(120),.5f,true)<-.4f);
    p.rt=1;
    early.sample(at(123),p);
    assert(early.correction(at(116),at(120),.5f,true)==0);
    p.rt=0;p.lt=1;
    m.sample(at(124),p);
    assert(m.correction(at(120),at(124),.5f,false)==0);
    m.observe(at(120),at(124),1,0,1,0,true,false);
    assert(!m.count && !m.use.confidence && !m.trained);
    auto gap=train(0,2,false,false);
    gap.sample(at(200),p);
    assert(gap.count==1 && !gap.use.confidence);
    auto cut=train(0,2,false,false);
    cut.sample(at(124),{});
    cut.observe(at(120),at(124),-19,0,-12,0,false,false);
    assert(cut.correction(at(120),at(124),.25f,true)==0);
    M constant;
    for(int i=0;i<120;i++){
        constant.sample(at(i),{{.7f,0,0,0}});
        if(i && !(i%3))constant.observe(at(i-3),at(i),25,0,18,0,false,false);
    }
    assert(!constant.use.confidence && constant.turns==39);
    // Cold start: no variance, gain, device profile, or change history.
    // These are the real display phases for 22.5 and 45 FPS. A transfer
    // remains visual when the direction disagrees or support is missing.
    for(int dir:{-1,1})for(int axis:{0,1}) {
        M early;
        Pad held; held.axis[axis]=dir*.72f;
        for(int i=0;i<=4;i++)early.sample(at(i),held);
        float x=axis?0:dir*26,y=axis?dir*26:0;
        early.observe(at(0),at(4),x,y,0,0,false,false,-x,-y);
        assert(early.turns==1 && early.use.confidence==0);
        early.sample(at(5),held);
        early.sample(at(6),{});
        early.sample(at(7),{});
        assert(early.correction(at(0),at(4),.25f,true)==0); // still held at tick 4
        assert(early.correction(at(4),at(7),.67f,false)>0);
        assert(early.retimed==1);
        early.clear();
        for(int i=0;i<4;i++)early.sample(at(i),held);
        for(int i=4;i<=7;i++)early.sample(at(i),{});
        early.observe(at(0),at(4),x,y,x*.6f,y*.6f,false,false);
        assert(early.correction(at(0),at(4),.25f,true)<-.4f);
        assert(early.braked==1);
        early.clear();
        for(int i=0;i<=6;i++)early.sample(at(i),held);
        early.observe(at(0),at(2),-x,-y,x*.6f,y*.6f,false,false);
        assert(!early.pulse.level);
        early.observe(at(2),at(4),x,y,0,0,false,false,x,y);
        assert(!early.pulse.level);
        early.observe(at(4),at(6),x,y,0,0,false,true);
        assert(!early.pulse.level);
    }
    // A settled fit can brake on the very next paint, before the
    // delayed average has crossed the new release. No invented yaw.
    for(int dir:{-1,1}){
        Pad held{{.65f*dir,0,0,0}};
        M z;
        for(int i=0;i<=6;++i) {
            z.sample(at(i),held);
            if(i==4 || i==6)z.observe(at(i-2),at(i),dir*18,0,dir*12,0,false,false);
        }
        assert(z.continuous && !z.use.confidence);
        auto edge=[&](Pad change){
            auto next=z;
            next.sample(at(7),held);
            next.sample(at(8),change);
            // A release at tick 8 is not evidence that an older buffered
            // image should already have been stationary.
            assert(next.correction(at(4),at(6),.5f,true,false)==0);
            return next.correction(at(4),at(6),.5f,true,true);
        };
        assert(edge({})<-.35f);
        assert(edge({{-.60f*dir,0,0,0}})<-.70f);
        assert(edge(held)==0 && edge({{0,.50f,0,0}})==0);
        assert(edge({{0,0,.50f,0}})==0 && edge({{},0,1})==0);
    }
    M stop;
    for(int i=0;i<9;i++)stop.sample(at(i),{{i<5?.8f:0.f,0,0,0}});
    stop.observe(at(0),at(4),32,0,16,0,false,false);
    assert(stop.pulse.level>0 && stop.correction(at(4),at(8),.5f,false)==0);
    for(bool reverse:{false,true}) {
        M fast;
        for(int i=0;i<=2;i++)fast.sample(at(i),{{.7f,.7f,0,0}});
        fast.observe(at(0),at(2),16,16,10,10,false,false);
        assert(fast.turns==1 && fast.pulse.level>.9f);
        Pad changed=reverse?Pad{{-.75f,-.75f,0,0}}:Pad{};
        fast.sample(at(3),changed);
        fast.sample(at(4),changed);
        assert(fast.correction(at(0),at(2),.5f,true)==0);
        if(!reverse)assert(fast.correction(at(2),at(4),.5f,false)>0);
        else assert(fast.correction(at(2),at(4),.5f,false)==0);
        changed.lt=1;
        fast.sample(at(5),changed);
        assert(!fast.pulse.level);
    }
    // evdev packet framing, signed sticks and unsigned triggers, overflow,
    // removal and a device that has no fresh events. No physical input.
    KfgPad::Device d;
    for(int j=0;j<6;j++){
        d.limits[j].minimum=j<4?-32768:0;
        d.limits[j].maximum=j<4?32767:255;
    }
    int fds[2];
    assert(pipe2(fds,O_CLOEXEC|O_NONBLOCK)==0);
    d.fd=fds[0];
    input_event events[]={
        {{},EV_ABS,ABS_RX,-32768},{{},EV_ABS,ABS_Y,32767},
        {{},EV_ABS,ABS_Z,255},{{},EV_ABS,ABS_RZ,128},{{},EV_SYN,SYN_REPORT,0}
    };
    assert(write(fds[1],events,sizeof(events))==sizeof(events));
    assert(d.readPad(p) && p.axis[0]==-1 && p.axis[3]==1 && p.lt==1 && p.rt>.5f);
    assert(d.readPad(p) && p.axis[0]==-1);
    M sub;
    d.monotonic=true;
    sub.sample(1100000000ull,p);
    input_event pulse[]={
        {{1,104000},EV_ABS,ABS_RX,32767},{{1,104000},EV_SYN,SYN_REPORT,0},
        {{1,108000},EV_ABS,ABS_RX,-32768},{{1,108000},EV_SYN,SYN_REPORT,0}
    };
    assert(write(fds[1],pulse,sizeof(pulse))==sizeof(pulse));
    assert(d.readPad(p,&sub,1112000000ull));
    sub.sample(1112000000ull,p);
    assert(sub.count==4 && sub.back(2).pad.axis[0]==1);
    Pad mean{},quad{};
    assert(sub.average(1100000000ull,1112000000ull,0,mean,quad));
    assert(std::abs(mean.axis[0]+1.f/3.f)<.001f);
    // A report split across two nonblocking drains must neither expose
    // mixed axes nor cause device rediscovery / loss of the learned fit.
    input_event partial[]={
        {{1,113000},EV_ABS,ABS_RX,32767},
        {{1,114000},EV_ABS,ABS_RY,32767},{{1,114000},EV_SYN,SYN_REPORT,0}
    };
    assert(write(fds[1],partial,sizeof(*partial))==sizeof(*partial));
    assert(d.readPad(p,&sub,1113500000ull) && p.axis[0]==-1 && d.dirty);
    assert(write(fds[1],partial+1,2*sizeof(*partial))==2*sizeof(*partial));
    assert(d.readPad(p,&sub,1117000000ull) && p.axis[0]==1 && p.axis[1]==1 && !d.dirty);
    assert(sub.back(0).stamp==1114000000ull && sub.count==5);
    assert(write(fds[1],partial,sizeof(*partial))==sizeof(*partial));
    assert(d.readPad(p,&sub,1120000000ull));
    assert(!d.readPad(p,&sub,1153000000ull));
    d.partialSince=0;
    input_event drop{{},EV_SYN,SYN_DROPPED,0};
    assert(write(fds[1],&drop,sizeof(drop))==sizeof(drop));
    assert(!d.readPad(p));
    close(fds[1]);assert(!d.readPad(p));d.closePad();
    // Discovery off, no thread, no retained model.
    KfgPad off;
    off.enable(false);
    off.sample(gap,at(201));assert(!gap.count && !off.started);
    puts("PASS direct RX/RY, diagonal, flat pan, stationary stick and 32 delay/axis/curve cases, ambiguous sticks, release, triggers, cut, gap, stale, evdev");
}
