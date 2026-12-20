// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual compositor decision code, including cut/quiet metadata.
#include "kfg_forecast.hpp"
#include "kfg_intent.hpp"
extern "C" int step_at(int slot, unsigned cap, unsigned id, int arrival, int valid,
                       int cut, int quiet, int turn, float *phase, float *ratio, int *analyze, int *delay, int *slow) {
    static KfgForecast clock;
    KfgForecast::Pair pair{bool(valid),1,1,true,bool(cut),bool(quiet)};
#ifndef KFG_P4_CONTROL
    pair.turn=turn;
#endif
    const auto s=arrival?clock.arrive(id,slot,cap,90,id>1,pair):clock.held(id,slot,cap,90,pair);
    *phase=float(s.num)/s.den;
    *ratio=s.ratio;
    *analyze=s.analyze;
    *delay=clock.delay;
#ifdef KFG_P4_CONTROL
    *slow=0;
#else
    *slow=clock.longPair(s,90);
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
    static KfgIntent intent;
    constexpr uint64_t dt=11111111;
    auto now=(tick+1000)*dt, b=(last+1000)*dt, a=b-interval*dt;
    intent.sample(now,{{pad[0],pad[1],pad[2],pad[3]},pad[4],pad[5]});
    if(valid)
        intent.observe(a,b,stats[6],stats[7],stats[20],stats[21],stats[0]==1,stats[3]==0,stats[4],stats[5]);
    if(mode=='B')return intent.correction(b,now,phase,false);
    if(mode=='S'||mode=='P')return intent.correction(a,b,phase,mode=='P');
    return 0;
}
