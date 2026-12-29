// SPDX-License-Identifier: GPL-3.0-or-later
// Unit test for unequal source/display clocks. The measured positions are
// scheduler decisions under ideal camera measurements, not shader output.
#include "kfg_forecast.hpp"
#include "kfg_intent.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

using F=KfgForecast;
using Phase=F::Phase;

struct Point {
    double x,y;
    Point operator+(Point b) const {return {x+b.x,y+b.y};}
    Point operator-(Point b) const {return {x-b.x,y-b.y};}
    Point operator*(double k) const {return {x*k,y*k};}
    double square() const {return x*x+y*y;}
};

// Integrate a unit-speed camera in display-tick units: right, a direct
// reversal, a stop, then a continuous sweep across the 7/0 sector seam.
static Point path(double tick,unsigned hz){
    double t=tick/hz;
    constexpr double arc=.4;
    if(t<7)return {tick,0};
    if(t<10)return {(14.-t)*hz,0};
    if(t<=11)return {4.*hz,0};
    double a=(t-14)*arc;
    return {hz*(4.+(std::sin(a)+std::sin(3*arc))/arc),
            hz*(std::cos(3*arc)-std::cos(a))/arc};
}

struct Result {
    unsigned samples=0,corrected=0,conflicts=0,quiet=0;
    double sum=0,peak=0;
    void add(Point delta){
        double e=delta.square();
        assert(std::isfinite(e));
        sum+=e;
        peak=std::max(peak,std::sqrt(e));
        ++samples;
    }
    double rms()const{return std::sqrt(sum/samples);}
};

static Result run(unsigned hz,bool panel,bool spare,double offset){
    F f;
    Result result;
    F::Pair p{};
    Point start{},end{},shown{};
    unsigned source=0,slot=0;
    double time=-offset;
    for(unsigned t=0;t<18*hz;t++){
        bool arrival=t==slot;
        auto raw=arrival?f.arrive(++source,t,hz/2,hz,t!=0,p)
                        :f.held(source,t,hz/2,hz,p);
        auto step=f.align(raw,p,arrival,spare);
        assert(raw.analyze==step.analyze);
        if(hz==60){
            assert(!f.media.active && !f.media.corrected && step.phase!=Phase::Project);
            assert(!f.allowLead(p,hz));
        }
        if(panel || !spare || !F::Motion::fit(p) || f.matrix.conflict)
            assert(!f.media.corrected);
        if(f.matrix.conflict || p.quiet){
            assert(!f.allowLead(p,hz));
            result.conflicts+=f.matrix.conflict;
            result.quiet+=p.quiet;
        }
        if(f.media.corrected){
            assert(f.media.stride>0 && f.media.stride<=.5f);
            ++result.corrected;
        }
        if(arrival){
            // The new real displacement is measured AFTER making the
            // arrival decision. The next held step is allowed to see it.
            start=end;
            end=path(panel?t:time,hz);
            Point motion=(end-start)*10.;
            bool still=motion.square()<.0001;
            p={step.analyze,source,source,true,false,still,!still,!still,
               float(motion.x),float(motion.y),float(.6*motion.x),float(.6*motion.y)};
            // Continuously cross row boundaries from 20 FPS to half
            // refresh. Quantize only the latch, never the source time.
            double rate=20.+(hz*.5-20.)*(.5+.5*std::cos(time*1.1/hz));
            time+=hz/rate;
            slot=unsigned(std::ceil(time-1e-8));
            assert(slot>=t+2 && slot<=t+5);
        }
        Point last=shown;
        assert(step.den>0);
        double phase=double(step.num)/step.den;
        switch(step.phase){
        case Phase::Bridge: case Phase::Settle:
            assert(phase>0 && phase<1);
            shown=start+(end-start)*phase;
            break;
        case Phase::Native: shown=end;break;
        case Phase::Carry: shown=start;break;
        case Phase::Repeat: break;
        case Phase::Project:
            assert(!arrival && raw.phase==Phase::Project);
            assert(p.ready() && !p.cut && !p.quiet);
            assert(F::horizon(step)<=F::horizon(raw));
            f.retime(step,0);
            shown=end+(end-start)*f.previousProjection;
            break;
        }
        if(t>hz){
            // A fixed two-tick reference includes the cost of switching
            // clocks. Do not realign the reference at a delay change.
            Point expected=path(t-2,hz)-path(t-3,hz);
            result.add((shown-last)-expected);
            if(t>10*hz+12 && t<11*hz)assert((shown-last).square()<1.e-10);
        }
    }
    assert((hz==60 || result.conflicts) && result.quiet);
    return result;
}

// Opposite or perpendicular live stick samples must not advance a still
// moving camera. This tests the input guard independently of image timing.
static void sticks(unsigned hz,int octant){
    const uint64_t dt=1000000000ull/hz;
    const float a=octant*.7853981634f,x=std::cos(a),y=std::sin(a);
    for(auto axis:{Point{-x,-y},Point{-y,x},Point{0,0}}){
        KfgIntent intent;
        for(unsigned t=0;t<24;++t){
            uint64_t now=(1000+t)*dt;
            intent.sample(now,{{.8f*x,.8f*y,0,0},0,0});
            if(t>=2 && !(t%2))intent.observe(now-2*dt,now,20*x,20*y,
                                              12*x,12*y,false,false,-20*x,-20*y);
        }
        assert(intent.cameraLead(1023*dt,dt,true,1)>0);
        intent.sample(1024*dt,{{float(.8*axis.x),float(.8*axis.y),0,0},0,0});
        assert(intent.cameraLead(1024*dt,dt,true,1)==0);
        float brake=intent.correction(1020*dt,1022*dt,.5f,true,true);
        assert(brake>=-1 && brake<=0);
    }
}

int main(){
    puts("hz,source,offset,control_rms,aligned_rms,control_peak,aligned_peak,corrected,conflict,quiet");
    for(unsigned hz:{60u,80u,90u}){
        for(int d=0;d<8;++d)sticks(hz,d);
        unsigned active=0;
        for(bool panel:{false,true})for(double offset:{0.,.25,.5,.75}){
            auto a=run(hz,panel,false,offset),b=run(hz,panel,true,offset);
            // A rate sweep can show isolated spikes at a transition.
            // Report peaks separately. Require no intervention on a
            // panel-timed camera and less total error on a free clock.
            if(panel || hz==60)assert(a.sum==b.sum && a.peak==b.peak);
            else assert(b.sum<a.sum);
            active+=b.corrected;
            printf("%u,%s,%.2f,%.6f,%.6f,%.6f,%.6f,%u,%u,%u\n",hz,
                panel?"panel":"independent",offset,a.rms(),b.rms(),a.peak,b.peak,
                b.corrected,b.conflicts,b.quiet);
        }
        assert((active>0)==(hz!=60));
    }
}
