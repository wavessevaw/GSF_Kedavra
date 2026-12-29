// SPDX-License-Identifier: GPL-3.0-or-later
// Unit test for the actual scheduler. Distances are kinematic, not rendered FPS.
#include "kfg_forecast.hpp"
#include "kfg_intent.hpp"
#include <cassert>
#include <cstdio>
#include <cmath>
using F=KfgForecast;
using P=F::Phase;
struct Score {
    double energy=0,peak=0; int frames=0,corrected=0;
    void add(double step,bool active){
        double u=std::abs(step-1.);
        peak=std::max(peak,u);energy+=u*u;frames++;corrected+=active;
    }
    double rms()const{return std::sqrt(energy/frames);}
};
static Score check(unsigned hz,unsigned rate,int octant,bool panel,bool spare,int offset) {
    F f;Score score;
    unsigned src=0,next=0,gap=0;
    double x=0,last=0,scoreLast=0;
    double base=double(hz)/rate;
    const float angle=octant*.7853981634f;
    F::Pair p{};
    for(unsigned t=0;t<hz*4;++t){
        bool arrive=t==next;
        auto raw=arrive?f.arrive(++src,t,hz/2,hz,t!=0,p):f.held(src,t,hz/2,hz,p);
        auto s=f.align(raw,p,arrive,spare);
        if(f.media.corrected){
            // A second paint can happen before a pending timestamp is
            // visible. It cannot consume the phase or discard the fit.
            const auto prior=f.media;
            auto duplicate=f.held(src,t,hz/2,hz,{});
            assert(f.align(duplicate,{},false,false).phase==P::Repeat);
            assert(f.media.corrected && f.media.n==prior.n &&
                   f.media.position==prior.position && f.media.tick==prior.tick);
        }
        if(panel || !spare || hz%rate==0)assert(!f.media.corrected);
        if(hz==60){
            assert(!f.media.active && !f.media.corrected && s.phase!=P::Project);
            assert(s.phase==raw.phase && s.num==raw.num && s.den==raw.den);
            if(t>3 && panel)assert(s.phase!=P::Repeat);
        }
        if(arrive){
            next=(src*hz+offset)/rate;
            float span=panel?float(t-gap):float(base);
            float a=10.f*span*std::cos(angle),b=10.f*span*std::sin(angle);
            last=x;x=panel?t:(src-1)*base;
            p={src>=2,src,src,true,false,false,true,true,a,b,.6f*a,.6f*b};
            gap=t;
        }
        double pos=last;
        if(s.phase==P::Native)pos=x;
        if(s.phase==P::Carry)pos=last;
        if(s.phase==P::Bridge || s.phase==P::Settle){
            assert(s.num>0 && s.num<s.den);
            pos=last+(x-last)*s.num/s.den;
        }
        if(s.phase==P::Project){
            pos=x+(x-last)*F::horizon(s);
            f.retime(s,0);
        }
        if(s.phase==P::Repeat)pos=scoreLast;
        if(t>hz)score.add(pos-scoreLast,f.media.corrected);
        scoreLast=pos;
    }
    return score;
}
static void guards(unsigned hz,int dir){
    F f;
    float x=20.f*std::cos(dir*.7853981634f),y=20.f*std::sin(dir*.7853981634f);
    if(hz!=60){
        F stopped;
        stopped.span=2;stopped.delay=2;
        F::Pair a{true,1,1,true,false,false};
        assert(stopped.currentPair(3,hz/2,hz,a));
        stopped.id=1;stopped.primed=true;
        auto restart=stopped;
        auto midpoint=restart.arrive(2,3,hz/2,hz,true,a,true);
        assert(midpoint.phase==P::Bridge && midpoint.num*2==midpoint.den);
        auto fallback=stopped;
        auto ordinary=fallback.arrive(2,3,hz/2,hz,true,a,false);
        assert(ordinary.phase==P::Bridge && ordinary.num*3==ordinary.den*2);
        auto slow=stopped;
        slow.span=5;slow.sustained=3;
        assert(slow.currentPair(4,hz/2,hz,a));
        auto first=slow.arrive(2,4,hz/2,hz,true,a,true);
        assert(first.phase==P::Bridge && first.num*3==first.den);
        auto second=slow.held(2,5,hz/2,hz,a);
        assert(second.phase==P::Settle && second.num*3==second.den*2);
        assert(slow.held(2,6,hz/2,hz,a).phase==P::Native);
        assert(!slow.currentPair(10,hz/2,hz,a));
        slow.reset();
        assert(!slow.restarting);
        a.x=x;a.y=y; // translation without a perspective term
        assert(!stopped.currentPair(3,hz/2,hz,a));
    }
    F::Pair p={true,1,1,true,false,false,true,true,x,y,x*.6f,y*.6f};
    f.matrix.observe(p,2,hz);
    p.seq=p.completed=2;
    f.matrix.observe(p,3,hz);
    assert(f.matrix.vote>.5 && !f.matrix.conflict);
    p.seq=p.completed=3;
    p.x=-x;p.y=-y;
    f.matrix.observe(p,2,hz);
    assert(f.matrix.conflict && !f.allowLead(p,hz));
    p.seq=p.completed=4;p.quiet=true;
    f.matrix.observe(p,2,hz);
    assert(!f.matrix.reliability);
    p.seq=p.completed=5;p.cut=true;
    f.matrix.observe(p,2,hz);
    assert(!f.matrix.used && !f.matrix.vote);
    KfgIntent intent;
    const uint64_t dt=1000000000ull/hz;
    for(int t=0;t<20;++t){
        uint64_t now=(t+1000)*dt;
        intent.sample(now,{{.04f*x,.04f*y,0,0},0,0});
        if(t>=2 && t%2==0)intent.observe(now-2*dt,now,x,y,x*.6f,y*.6f,false,false,-x,-y);
    }
    intent.sample(1020*dt,{{-.04f*x,-.04f*y,0,0},0,0});
    assert(intent.cameraLead(1020*dt,dt,true,2)==0);
    assert(intent.correction(1016*dt,1018*dt,.5,true,true)<=0);
}
// Startup: one late source with only a coarse centre estimate, then
// repeat 2-tick arrivals. Test expiration and a source 1 FPS below cap
// on the two panels that use fractional timing. The panel-timed twin
// must never use the source clock.
static void acquisition(unsigned hz,bool panel,bool nearCap){
    unsigned cap=hz/2,rate=cap-1;
    F f; F::Pair p{};
    unsigned src=0,next=0;
    double last=0;
    bool corrected=false;
    for(unsigned t=0;t<=100;++t){
        bool arrive=t==next;
        auto raw=arrive?f.arrive(++src,t,cap,hz,t!=0,p):f.held(src,t,cap,hz,p);
        auto s=f.align(raw,p,arrive,true);
        if(panel)assert(!f.media.corrected);
        if(f.media.corrected)corrected=true;
        if(arrive){
            next=nearCap?(src*hz+rate-1)/rate:src*2+1;
            const float dx=panel?14.5f*f.span:(src==2?32.f:29.f);
            p={src>1,src,src,true,false,false,src>2,true,dx,0,src>2?16.f:0.f,0};
        }
        double x=double(src)-2.+double(s.num)/s.den;
        if(s.phase==P::Native)x=src-1;
        if(s.phase==P::Project){
            x=src-1+f.horizon(s);
            f.retime(s,0);
        }
        if(s.phase==P::Repeat)x=last;
        if(!panel && t>10)assert(std::abs((x-last)*(nearCap?double(hz)/rate:2.)-1.)<.20);
        last=x;
    }
    assert(corrected!=panel);
    if(!nearCap)assert(!f.media.active);
}

static void resumeGuard(){
    F f;
    f.span=5;f.sustained=3;f.id=1;f.primed=true;f.delay=2;
    F::Pair still{true,1,1,true,false,false};
    F::Pair moving{true,2,2,true,false,false,true,true,24,0,15,0};
    f.arrive(2,4,45,90,true,still,true);
    f.held(2,5,45,90,moving);
    f.held(2,6,45,90,moving);
    auto busy=f;
    busy.displayPressure(1);
    auto shortStep=busy.held(2,7,45,90,moving);
    assert(shortStep.phase!=P::Project || (busy.projectionSpan==4 && F::horizon(shortStep)<=.25f));
    for(unsigned j=1;j<=2;j++){
        auto step=f.held(2,6+j,45,90,moving);
        assert(step.phase==P::Project && f.projectionSpan==3);
        assert(std::abs(F::horizon(step)-float(j)/3)<1.e-5);
        f.retime(step,0);
        assert(f.reached==int(j)*10);
    }
    auto bridge=f.arrive(3,9,45,90,true,moving);
    assert(bridge.phase==P::Bridge && std::abs(bridge.ratio-5.f/3)<1.e-5);
    assert(bridge.resumed && bridge.analysisRatio(1.25f,false)==bridge.ratio);
    assert(bridge.analysisRatio(1.25f,true)==1.f && bridge.analysisRatio(0.f,false)==0.f);
    auto next=f.arrive(4,13,45,90,true,moving);
    assert(!next.resumed && next.analysisRatio(.8f,false)==.8f);
    assert(!f.restarting && !f.projectionSpan);
}

int main(){
    resumeGuard();
    for(unsigned hz:{80u,90u})for(bool panel:{false,true})for(bool nearCap:{false,true})
        acquisition(hz,panel,nearCap);
    puts("hz,fps,octant,offset,control_rms,aligned_rms,aligned_peak,corrected,slots");
    for(unsigned hz:{60u,80u,90u})for(int d=0;d<8;++d){
        guards(hz,d);
        for(unsigned rate=20;rate<=hz/2;++rate)
        for(unsigned offset:{0u,rate/2,rate-1}){
            auto a=check(hz,rate,d,false,false,offset);
            auto b=check(hz,rate,d,false,true,offset);
            auto display=check(hz,rate,d,true,true,offset);
            if(hz==60){
                assert(!b.corrected && a.rms()==b.rms());
                assert(display.peak<1.e-6);
            }
            assert(b.rms()<=a.rms()+1.e-6);
            printf("%u,%u,%d,%u,%.6f,%.6f,%.6f,%d,%d\n",hz,rate,d,offset,
                a.rms(),b.rms(),b.peak,b.corrected,b.frames);
        }
    }
}
