// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kfg_plan.h"

// Reuse only the real-image pyramid, forward/backward search and camera statistics.
// The SELECT and WARP pipeline slots in this build contain velocity and predict.
static inline void kfg_predict_analyze(kfg_plan *p, uint32_t w, uint32_t h,
                                      uint32_t a, uint32_t b, int have_a,
                                      int prev_pair, const kfg_tuning *tune) {
    kfg_plan_flow(p,w,h,a,b,b,have_a,prev_pair,tune);
    if (!have_a) return;
    uint32_t asz[2], luma[2], blocks[2];
    kfg_analysis_size(w,h,asz);
    kfg_level_size(asz[0],asz[1],1,luma);
    kfg_select_size(asz[0],asz[1],blocks);
    kfg_pass *x=kfg_plan_add(p,KFG_SHADER_SELECT,kfg_ref(KFG_ROLE_PAIR_SELECT,b,0),"velocity");
    x->slots[0]=kfg_ref(KFG_ROLE_LUMA,a,1);
    x->slots[1]=kfg_ref(KFG_ROLE_LUMA,b,1);
    x->slots[2]=kfg_ref(KFG_ROLE_FLOW,b,2);
    x->slots[3]=kfg_ref(KFG_ROLE_STATS,b,0);
    x->nslots=4;
    for(int i=0;i<2;++i) {
        x->params.src_size[i]=(int)luma[i];
        x->params.full_size[i]=(int)asz[i];
    }
    kfg_set_domain(x,blocks,8,8);
}

static inline void kfg_predict_output(kfg_plan *p,uint32_t w,uint32_t h,
                                     uint32_t a,uint32_t b,float horizon,int transfer) {
    p->n=0;
    uint32_t size[2]={w,h},asz[2];
    kfg_analysis_size(w,h,asz);
    kfg_pass *x=kfg_plan_add(p,KFG_SHADER_WARP,kfg_ref(KFG_ROLE_OUTPUT,0,0),"extrapolate");
    x->slots[0]=kfg_ref(KFG_ROLE_COLOR,a,0);
    x->slots[1]=kfg_ref(KFG_ROLE_COLOR,b,0);
    x->slots[2]=kfg_ref(KFG_ROLE_PAIR_SELECT,b,0);
    x->slots[3]=kfg_ref(KFG_ROLE_STATS,b,0);
    x->nslots=4;
    for(int i=0;i<2;++i) {
        x->params.src_size[i]=(int)asz[i];
        x->params.full_size[i]=(int)size[i];
        x->params.scale[i]=(float)size[i]/(float)asz[i];
    }
    x->params.t=horizon;
    x->params.flags=kfg_transfer_flags(transfer);
    kfg_set_domain(x,size,8,8);
}
