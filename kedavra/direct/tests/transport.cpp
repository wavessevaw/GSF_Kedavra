// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../gamescope/src/kfg/kfg_direct.hpp"
#include <cassert>
using namespace EclipseDirect;
int main(){
    Budget budget;
    assert(budget.select(44,100,0,0,0,false)==44);
    assert(budget.select(44,110,23,0,24,false)==44);
    assert(budget.select(44,120,24,0,25,false)==0);
    assert(budget.select(44,122,24,0,25,false)==0);
    assert(budget.select(44,6000000000,24,0,25,false)==44);
    assert(budget.select(44,6000000001,30,1,44,false)==44);
    assert(budget.select(44,6000000002,31,1,46,true)==0);
    assert(budget.select(45,6000000003,31,1,46,true)==45);
    assert(budget.select(45,6000000004,31,1,142,false)==0 && budget.pauses==3);
    Server s;Client c;
    s.update(5,1280,800);
    assert(!c.ready(5));
    s.update(5,1280,800);
    assert(c.ready(5));
    Packet p{};p.view=c.view;p.ns=now();p.serial=4;
    assert(c.publish(p));s.update(5,1280,800);
    assert(s.available(1280,800)==1);
    assert(c.publish(p));s.update(5,1280,800);
    p.serial=5;p.ns+=500000000;
    assert(c.publish(p));s.update(5,1280,800);
    p.serial=6;p.ns=now()-2*Expire;
    assert(c.publish(p));s.update(5,1280,800);
    p.serial=7;p.ns=now();p.motion=2;
    assert(c.publish(p));s.update(5,1280,800);
    assert(s.packets==1 && s.invalid==4);
    s.update(55,1280,800);assert(!s.online() && !s.available(1280,800));
    assert(!c.ready(5));
    puts("PASS stale, future, duplicate, malformed motion, game switch and budget backoff");
}
