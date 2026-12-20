// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual compositor decision code, including cut/quiet metadata.
#include "kfg_forecast.hpp"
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
