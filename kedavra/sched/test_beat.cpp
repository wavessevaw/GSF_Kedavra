// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_beat.hpp"
#include "kfg_forecast.hpp"
#include "kfg_plan.h"
#include <cassert>
#include <cstdio>
int main(){
    for(uint64_t period:{11111111ull,12500000ull,16666667ull}){
        for(int drift:{-50000,-1000,1000,50000}){
            KfgBeat p;
            uint64_t time=1000000000;
            int64_t old=0; int wrong=0;
            for(int i=0;i<36000;++i){
                const auto ix=p.observe(time,period);
                assert(ix==i);
                assert(p.observe(time,period)==i);
                assert(p.observe(time-period/10,period)==i);
                assert(p.observe(time+period/8,period)==i);
                auto fixed=int64_t(std::llround(double(time-1000000000)/period));
                if(i && fixed!=old+1)++wrong;
                old=fixed;
                time+=period+drift;
            }
            printf("period=%lu drift=%d baseline=%d candidate=%lu\n",period,drift,wrong,p.gaps);
            assert(!p.gaps && p.repaints==108000);
            assert(p.observe(time+2*period,period)==36002 && p.gaps==2);
            assert(p.observe(time+3*period,period+100)==36003);
            assert(p.observe(time+4*period,period*2)==36004);
            assert(p.observe(time+5*period,0)==36004);
            assert(p.fits(p.target-period,1100.,950.,false));
            assert(!p.fits(p.target-1000000,1100.,950.,false));
            assert(!p.fits(p.target+1000,1.,1.,true));
            assert(p.fits(p.target-2800000,2000.,990.,true));
            p.suspend();
            assert(!p.fits(p.target-period,1100.,950.,false));
            assert(p.observe(time+900*period,period)==36005 && p.gaps==2);
        }
    }
    const uint64_t period=11111111;
    assert(kfg_camera_ratio(period*2,period*2)==1.f);
    printf("on-paint ratios %.4f, %.4f; slot ratio %.4f\n",
       kfg_camera_ratio(2*period+2000000,2*period-2000000),
       kfg_camera_ratio(2*period-2000000,2*period+2000000),kfg_camera_ratio(2*period,2*period));
    using F=KfgForecast;
    F::Pair view{true,1,1,true,false,false};
    view.zoom=-10; assert(view.radial());
    view.spin=8; assert(!view.radial());view.spin=0;
    view.quiet=true;assert(!view.radial());
    F f;f.span=2;f.delay=1;f.primed=true;f.id=1;f.anchor=0;
    assert(!f.currentPair(2,45,90,view));
    f.wakeWindow=2;
    assert(f.currentPair(2,45,90,view));
    assert(!f.currentPair(2,30,60,view));
    f.shutterPause=1;assert(!f.currentPair(2,45,90,view));f.shutterPause=0;
    auto b=f.arrive(2,2,45,90,true,view,true);
    assert(b.phase==F::Phase::Bridge && b.num*2==b.den);
    assert(f.held(2,3,45,90,view).phase==F::Phase::Native);
    assert(f.held(2,4,45,90,view).phase==F::Phase::Repeat);
    f.reset();assert(f.wakeWindow==0 && !f.zoomSpan);
    view.quiet=false;
    f.span=3;f.delay=1;f.primed=true;f.id=1;f.anchor=0;
    assert(!f.currentPair(2,45,90,view)); // zoom is not at rest
    view.zoom=0;
    assert(f.currentPair(2,45,90,view));
    f.due=true;
    assert(!f.currentPair(2,45,90,view));
    assert(!f.pauseCanopy());
    f.slowWarp=1;
    assert(f.pauseCanopy());
    for(int reverse:{0,1}){
        f.reset();f.span=2;f.delay=1;f.primed=true;f.id=1;f.anchor=0;
        view.zoom=-10;
        f.arrive(2,2,45,90,true,view);
        view.zoom=reverse?10:-11;
        assert(f.held(2,3,45,90,view).phase==F::Phase::Native);
        auto p=f.held(2,4,45,90,view);
        assert(p.phase==F::Phase::Project && p.num==1 && p.den==(reverse?3:2));
    }
}
