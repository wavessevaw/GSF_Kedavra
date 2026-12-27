// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gamescope/src/kfg/kfg_display.hpp"
#include "../engine/kfg_plan.h"
#include <cassert>
#include <initializer_list>

int main()
{
    for (const uint64_t dt : { 11111111ULL, 16666667ULL }) {
        KfgDisplay d;
        assert(!d.observe(dt,dt,0xffffffffu).regular);
        assert(d.observe(2*dt,dt,0).regular);
        auto miss=d.observe(4*dt,dt,2);
        assert(!miss.regular && miss.missed==1);
        assert(d.observe(37*dt,dt,35).missed==32);
        assert(!d.observe(38*dt,dt,37).regular);
        assert(!d.observe(39*dt,dt+1,38).regular);
        assert(!d.observe(39*dt,dt+1,39).regular);
        d={};
        assert(!d.observe(dt,dt,0).regular);
        assert(d.observe(2*dt,dt,0).regular);
        assert(!d.observe(2*dt+dt/2,dt,0).regular);
    }
    for (int prev : {-1, 0}) {
        for (int mode : {KFG_TRANSFER_SDR,KFG_TRANSFER_SCRGB,KFG_TRANSFER_PQ}) {
            kfg_plan p;
            kfg_tuning t=kfg_default_tuning();
            t.transfer=mode;
            t.camera_ratio=1.0f;
            kfg_plan_analyze(&p,1280,800,0,1,1,1,prev,&t);
            int stats=0;
            for (unsigned i=0;i<p.n;++i) {
                const auto &x=p.pass[i];
                if(x.shader!=KFG_SHADER_STATS) continue;
                ++stats;
                assert(x.params.dst_size[0]==KFG_STATS_WIDTH);
                if(x.params.flags & KFG_FLAG_GLOBAL) continue;
                const bool wanted=prev>=0 && mode==KFG_TRANSFER_SDR;
                assert(!!(x.params.flags & KFG_FLAG_TEMPORAL)==wanted);
                assert(x.nslots==(wanted?4:3));
                if(wanted) assert(x.slots[3].ring==0 && x.slots[3].role==KFG_ROLE_STATS);
            }
            assert(stats==2);
            for (float phase : {1.f/3,.5f,2.f/3}) {
                kfg_plan_generate(&p,1280,800,0,1,1,phase,kfg_transfer_flags(mode));
                assert(p.n==1 && p.pass[0].shader==KFG_SHADER_WARP);
            }
        }
    }
}
