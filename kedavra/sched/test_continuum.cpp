// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_continuum.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>
#include <cmath>

struct Score{
    double sse=0,peak=0; int terms=0,draws=0,native=0;
    void add(double step){
        sse+=(step-1)*(step-1); peak=std::max(peak,std::abs(step-1));++terms;
    }
    double rms()const{return std::sqrt(sse/terms);}
};

static Score run(unsigned base,unsigned hz,bool enabled,int mode=0,int offset=0){
    KfgForecast f;
    KfgPairClock clock;
    KfgContinuum cv;
    Score result;
    std::vector<double> time{0};

    std::mt19937 rand(base*102+offset);
    uint64_t previousRight=0;float previousPhase=0;
    int id=0;double previous=0;
    uint64_t dt=1000000000ull/hz,signal=0;
    for(int n=0;n<=int(hz)*11;++n){
        double s=(double(id)*hz/base)+.1*offset;
        int latch=int(ceil(s-1e-10));
        bool late=mode==3 && id%13==7;
        if(late)++latch;
        bool arrival=n==latch;
        uint64_t target=(1000+n)*dt;
        KfgForecast::Pair p{};
        p.valid=id>1; p.mapped=true;p.seq=p.completed=id;
        if(id>1){
            p.turn=true;p.x=float(36*(time[id]-time[id-1]));p.lx=.6f*p.x;
            if(mode==4&&id%5==2)p.cut=true;
            if(mode==6)p.x*=id%2?-1:1;
        }
        if(arrival){
            time.push_back(mode==1?n:s);++id;
            signal=uint64_t((1000+s-.24)*dt+.5);
            if(mode==5)signal=0;
            if(mode==7)signal-=rand()%(dt/3);
        }
        if(!id)continue;
        auto d=clock.plan(f,n,id,hz,arrival,id>1,p);
        bool original=d.generated();
        bool spare=mode!=2 && !(mode==8 && ((n+offset)%3==0));
        if(enabled)cv.apply(clock,d,f,n,hz,arrival,p,signal,target,dt,spare);
        if(!spare)assert(!d.subphase);
        if(d.generated()){
            if(previousRight==d.right.id)assert(d.phase()-previousPhase>=.16999f);
            previousPhase=d.phase();previousRight=d.right.id;
        }
        if(d.subphase>0){
            assert(enabled&&p.ready()&&!p.cut&&(!d.immediate||original)&&hz>=80&&mode!=2);
            if(!original)assert(d.right.id==uint64_t(id-arrival));
        }
        if(!d.right.id)continue;
        double pose=time.at(d.right.id);
        assert(d.right.id<=unsigned(id));
        if(d.generated()){
            assert(d.phase()>0&&d.phase()<1&&d.left.id+1==d.right.id);
            assert(int(d.right.id)==id||(arrival&&int(d.right.id)+1==id));
            pose=time.at(d.left.id)+(pose-time.at(d.left.id))*d.phase();
            if(n>int(hz))++result.draws;
        }else if(n>int(hz))++result.native;
        if(n>int(hz)){
            assert(pose>previous);result.add(pose-previous);
        }
        previous=pose;
    }
    if(mode==1||mode==2||mode==5||mode==6||hz<=60||base==30||base==45)
        assert(cv.adjusted==0);
    return result;
}
int main(){
    KfgWarpBudget cost{};assert(!cost.fits(1000,3000000,11111111));
    for(unsigned i=0;i<24;++i)cost.sample(i==4?3900:920);
    assert(cost.p95==920 && cost.fits(0,2000000,11111111));
    assert(!cost.fits(0,1000000,11111111));cost.sample(4400);
    assert(!cost.fits(0,10000000,11111111));
    // Loss of budget during (not only before) an interval must leave
    // sufficient separation for two opposite stick corrections.
    for(int hz:{80,90})for(int fps=20;fps<=hz/2;++fps)
        for(int o=0;o<10;++o)run(fps,hz,true,8,o);
    puts("hz,fps,mode,offset,control_rms_pct,continuum_rms_pct,control_peak_pct,continuum_peak_pct,warps_before,warps_after");
    for(int hz:{90,60})for(int fps:{20,25,26,27,28,29,30,45})
        if(fps<=hz/2)for(int mode=0;mode<8;mode++)for(int o=0;o<10;++o){
            auto a=run(fps,hz,false,mode,o),b=run(fps,hz,true,mode,o);
            assert(b.rms()<=a.rms()+1e-6 && b.peak<=a.peak+1e-6);
            if(mode==0 && hz==90 && fps>=25 && fps<30)assert(b.rms()<a.rms());
            if(mode<=2)assert(a.terms==10*hz&&a.terms==b.terms);
            printf("%d,%d,%d,%d,%.5f,%.5f,%.5f,%.5f,%d,%d\n",hz,fps,mode,o,100*a.rms(),100*b.rms(),100*a.peak,100*b.peak,a.draws,b.draws);
        }
}
