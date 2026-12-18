// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include "kfg_forecast.hpp"
int main(){
    for (unsigned m=2; m<=3; ++m){
        KfgForecast f;
        unsigned r=0,g=0,h=0;
        uint64_t id=0;
        for(int i=0;i<5400;++i){
            bool fresh=(i%m)==0;
            if(fresh){++id;f.latch(id,i,id>1);}
            auto d=f.choose(i,id,fresh,m,id>1,id,id,true,false,false);
            if(fresh){assert(d.show==KFG_SHOW_REAL && d.src_a==id);++r;}
            else if(id==1){assert(d.show==KFG_SHOW_REPEAT);++h;}
            else {
                assert(d.show==KFG_SHOW_GEN && d.phase_num==i%m && d.phase_den==m);
                assert(f.choose(i,id,false,m,true,id,id,true,false,false).show==KFG_SHOW_REPEAT);
                ++g;
            }
        }
        assert(r==5400/m && g==(r-1)*(m-1) && h==m-1);
    }
    KfgForecast f;
    assert(!f.latch(10,0,false));
    assert(f.latch(11,3,true));
    auto phase=[&](int t,uint64_t id,uint64_t seq,bool read=true,bool cut=false,bool quiet=false){
        return f.choose(t,id,false,3,true,seq,1,read,cut,quiet).show;
    };
    assert(phase(4,10,1)==KFG_SHOW_REPEAT);
    assert(phase(4,11,2)==KFG_SHOW_REPEAT);
    assert(phase(5,11,1)==KFG_SHOW_GEN);
    assert(phase(6,11,1)==KFG_SHOW_REPEAT);
    assert(f.latch(12,6,true));
    assert(phase(7,12,1,true,true)==KFG_SHOW_REPEAT);
    assert(phase(8,12,1,true,false,true)==KFG_SHOW_REPEAT);
    assert(f.refused==1 && f.quiet==1 && !f.misses);
    for(int i=1;i<=3;i++){
        assert(f.latch(12+i,6+i*3,true));
        assert(phase(7+i*3,12+i,i==1?0:1,false)==KFG_SHOW_REPEAT);
    }
    assert(f.cooldown==8 && f.throttles==1);
    for(int i=0;i<8;i++)assert(!f.latch(16+i,18+3*i,true));
    assert(f.latch(24,42,true));
    assert(phase(44,24,1)==KFG_SHOW_GEN);
    assert(!f.latch(25,70,true));
    assert(!f.latch(26,71,false));
    f.reset();
    assert(phase(72,26,1)==KFG_SHOW_REPEAT);
    for(int i=0;i<3;i++)f.sample(9000.,11111111);
    assert(f.cooldown==8);
}
