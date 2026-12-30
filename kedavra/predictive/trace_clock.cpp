// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual compositor decision code, including cut/quiet metadata.
#include "kfg_forecast.hpp"
#include "kfg_intent.hpp"
#include <cstdlib>
static unsigned panel(){
    const char *hz=std::getenv("KFG_REPLAY_HZ");
    return hz?unsigned(std::atoi(hz)):90u;
}
static KfgForecast clockModel;
static bool exposed=false;
extern "C" int apply_exposure(){return exposed;}
extern "C" int shutter_ticks(int span){
#ifdef KFG_MEDIA_CLOCK
    return clockModel.displayTicks(span,panel());
#elif defined(KFG_PANEL_CLOCK)
    return KfgForecast::shutterTicks(span,panel());
#else
    return span;
#endif
}
extern "C" int turn_clock(unsigned cap) {
#ifdef KFG_PANEL_CLOCK
    return KfgForecast::tracks(panel(),cap);
#else
    return panel()>=85 && cap*2>=panel();
#endif
}
static KfgForecast::Step current{};
static bool freshField=false;
static bool leadEligible=false;
static KfgIntent intent;
extern "C" float late_at(int slot) {
#ifdef KFG_MOTION_LOCK
    auto period=1000000000ull/panel();
    return intent.cameraLead((slot+1000)*period,period,leadEligible,clockModel.delay);
#else
    return 0;
#endif
}
extern "C" int fractional(){
#ifdef KFG_MEDIA_CLOCK
    return clockModel.media.corrected;
#else
    return 0;
#endif
}
extern "C" float analysis_ratio(float observed){
#ifdef KFG_MEDIA_CLOCK
    return current.analysisRatio(observed,fractional());
#else
    return observed;
#endif
}
extern "C" int pause_canopy(){
#ifdef KFG_PANEL_CLOCK
    return clockModel.pauseCanopy();
#else
    return 0;
#endif
}
extern "C" int reassess(){return freshField;}
extern "C" float set_timing(float adjustment){
#ifdef KFG_PANEL_CLOCK
    return clockModel.retime(current,adjustment);
#else
    return adjustment;
#endif
}
extern "C" int step_at(int slot, unsigned cap, unsigned id, int arrival, int valid,
                       int cut, int quiet, int turn, const float *stats, float *phase, float *ratio, int *analyze, int *delay, int *slow) {
    auto &clock=clockModel;
    KfgForecast::Pair pair{bool(valid),1,1,true,bool(cut),bool(quiet)};
#ifndef KFG_P4_CONTROL
    pair.turn=turn && !cut && !quiet;
#ifdef KFG_PANEL_CLOCK
    pair.seq=pair.completed=arrival?id-1:id;
    pair.x=stats[6];pair.y=stats[7];
    pair.lx=stats[20];pair.ly=stats[21];
    pair.zoom=stats[12];pair.spin=stats[14];
    const char *spare=std::getenv("KFG_REPLAY_SPARE");
    freshField=arrival && spare && spare[0]=='1' && clock.bridges &&
               clock.currentPair(slot,cap,panel(),pair);
    if(freshField)pair.cut=false;
#endif
#endif
#ifdef KFG_MOTION_LOCK
    pair.fast=clock.span>=2 && std::max(std::abs(pair.x),std::abs(pair.y))>=8.f*clock.span;
    const bool expose=clock.aperture(pair,panel());
#endif
#ifdef KFG_MEDIA_CLOCK
    auto s=arrival?clock.arrive(id,slot,cap,panel(),id>1,pair,freshField):clock.held(id,slot,cap,panel(),pair);
#else
    auto s=arrival?clock.arrive(id,slot,cap,panel(),id>1,pair):clock.held(id,slot,cap,panel(),pair);
#endif
#ifdef KFG_MOTION_LOCK
#if defined(KFG_MEDIA_CLOCK) && !defined(KFG_P4_CONTROL)
    s=clock.align(s,pair,arrival,spare && spare[0]=='1' && !freshField && clock.tracks(panel(),cap));
    exposed=clock.displayAperture(pair,expose);
#endif
    leadEligible=expose && !fractional() && clock.allowLead(pair,panel()) && !freshField &&
        (s.generated() || s.phase==KfgForecast::Phase::Carry ||
         (s.phase==KfgForecast::Phase::Native && !arrival));
#endif
    current=s;
    *phase=float(s.num)/s.den;
    *ratio=s.ratio;
    *analyze=s.analyze;
    *delay=clock.delay;
#ifdef KFG_P4_CONTROL
    *slow=0;
#else
    *slow=clock.longPair(s,panel());
#endif
    switch(s.phase) {
        case KfgForecast::Phase::Bridge:return 'B';
        case KfgForecast::Phase::Settle:return 'S';
        case KfgForecast::Phase::Project:return 'P';
        case KfgForecast::Phase::Repeat:return 'R';
        case KfgForecast::Phase::Carry:return 'C';
        default:return 'N';
    }
}

// Replay the same learner on GPU-recovered real-pair motion. Input files
// contain sample-and-hold axes in display order, never game motion labels.
extern "C" float intent_at(int tick, int last, int interval, char mode,
                           float phase, int valid, const float *stats, const float *pad) {
#ifdef KFG_PANEL_CLOCK
    if(mode=='P')phase=KfgForecast::horizon(current);
#endif

    const uint64_t dt=1000000000ull/panel();
    auto now=(tick+1000)*dt, b=(last+1000)*dt, a=b-interval*dt;
    intent.sample(now,{{pad[0],pad[1],pad[2],pad[3]},pad[4],pad[5]});
    if(valid)
        intent.observe(a,b,stats[6],stats[7],stats[20],stats[21],stats[0]==1,stats[3]==0,stats[4],stats[5]);
    if(panel()==60 || freshField || (fractional() && mode!='P'))return 0;
    if(mode=='B')return intent.correction(b,now,phase,false);
#ifdef KFG_PANEL_CLOCK
    if(mode=='S'||mode=='P')return intent.correction(a,b,phase,mode=='P',
        clockModel.delay==1 && clockModel.span==2);
#else
    if(mode=='S'||mode=='P')return intent.correction(a,b,phase,mode=='P');
#endif
    return 0;
}
