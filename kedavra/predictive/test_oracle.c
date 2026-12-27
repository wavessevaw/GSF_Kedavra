// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_predict.h"
#include <assert.h>

int main(void) {
    for(int transfer=0;transfer<3;++transfer)
    for(int seed=-1;seed<3;++seed)
    for(int burst=0;burst<2;++burst) {
        kfg_plan p;
        kfg_tuning t=kfg_default_tuning();
        t.transfer=transfer;
        t.camera_ratio=burst?0.f:1.f;
        kfg_predict_analyze(&p,1280,800,2,0,1,seed,&t);
        kfg_pass *s=&p.pass[p.n-2];
        assert(s->shader==KFG_SHADER_STATS && s->dst.ring==0);
        const int use=transfer==KFG_TRANSFER_SDR && seed==2 && !burst;
        assert(!!(s->params.flags & KFG_FLAG_ORACLE)==use);
        if(use) {
            assert(s->nslots==6 && s->slots[3].ring==2);
            assert(s->slots[4].role==KFG_ROLE_COLOR && s->slots[4].ring==2);
            assert(s->slots[5].role==KFG_ROLE_COLOR && s->slots[5].ring==0);
            assert(s->params.full_size[0]==1280 && s->params.full_size[1]==800);
        } else assert(s->nslots<=4);
    }
    return 0;
}
