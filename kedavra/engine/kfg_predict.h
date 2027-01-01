// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kfg_plan.h"

#define KFG_FLAG_ORACLE (1 << 24)
#define KFG_FLAG_CANOPY_PAUSE (1 << 25)
#define KFG_FLAG_NO_COVERAGE (1 << 26)
#define KFG_FLAG_DIRECT (1 << 27)
#define KFG_FLAG_NATIVE_FLOW (1 << 28)

// Score a previous real camera fit against the observed pair. Confidence
// is consumed by Resonance, never used to invent an endpoint.
static inline void kfg_pair_oracle(kfg_plan *p,uint32_t a,uint32_t b,int prev_pair,
                                   const kfg_tuning *tune,const uint32_t *asz) {
    // The final STATS pass already owns one lane per cell. A prior
    // real pair is the instrument, the new colour is held-out truth.
    kfg_pass *stats=&p->pass[p->n-1];
    if (stats->shader==KFG_SHADER_STATS && stats->nslots==4 &&
        prev_pair==(int)a && a!=b && tune->transfer==KFG_TRANSFER_SDR) {
        stats->slots[4]=kfg_ref(KFG_ROLE_COLOR,a,0);
        stats->slots[5]=kfg_ref(KFG_ROLE_COLOR,b,0);
        stats->nslots=6;
        stats->params.flags|=KFG_FLAG_ORACLE;
        stats->params.full_size[0]=(int)asz[0];
        stats->params.full_size[1]=(int)asz[1];
    }
}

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
    kfg_pair_oracle(p,a,b,prev_pair,tune,asz);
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

// A bridge is the final predicted phase, corrected against an arriving real
// image. Reuse its velocity slot until post-composite analysis overwrites it.
// The completed A->B field is the prior; no B->C flow solve on the flip path.
#define KFG_FLAG_BRIDGE 4096
#define KFG_FLAG_WITNESS 8192
#define KFG_FLAG_LONG_PAIR 16384
#define KFG_FLAG_EXPOSE_REAL 32768

// WARP alone reads these bits. Transport a 1/1024-pair offset to
// verified camera samples, retaining the original time for local motion.
static inline int kfg_late_camera(float ticks, unsigned span) {
    if(!(ticks>0 && ticks<=.45f) || span<2 || span>5)return 0;
    return (int)(ticks*1024.f/(float)span+.5f)<<16;
}

// Only WARP uses these keys. Keep the low-FPS corrections out of the
// regular paths. 1/3 = bridge/settle, 2 = long bridge OR settle,
// 4 = long projection, 5 = regular projection. See kfg_predict.comp.
static inline uint32_t kfg_warp_variant(const kfg_params *p) {
    // Specialization 7 stays optical. Eclipse reuses the otherwise
    // dormant bridge key only for a pair that carries a Direct atlas.
    if(p->flags & KFG_FLAG_PAIR)return (p->flags & KFG_FLAG_DIRECT)?1u:7u;
    if(p->flags & KFG_FLAG_EXPOSE_REAL)return 6u;
    int slow = p->flags & KFG_FLAG_LONG_PAIR;
    if (p->flags & KFG_FLAG_BRIDGE)
        return slow ? 2u : (p->level == 1 ? 3u : 1u);
    return slow ? 4u : 5u;
}

static inline void kfg_bridge_output(kfg_plan *p,uint32_t w,uint32_t h,
                                      uint32_t b,uint32_t c,float t,float ratio,int transfer) {
    uint32_t size[2]={w,h},asz[2],blocks[2];
    kfg_analysis_size(w,h,asz);
    kfg_select_size(asz[0],asz[1],blocks);
    p->n=0;
    for(int pass=0;pass<2;++pass){
        kfg_pass *x=kfg_plan_add(p,pass?KFG_SHADER_WARP:KFG_SHADER_SELECT,
            pass?kfg_ref(KFG_ROLE_OUTPUT,0,0):kfg_ref(KFG_ROLE_PAIR_SELECT,c,0),
            pass?"bridge":"confirm");
        x->slots[0]=kfg_ref(KFG_ROLE_COLOR,b,0);
        x->slots[1]=kfg_ref(KFG_ROLE_COLOR,c,0);
        x->slots[2]=kfg_ref(KFG_ROLE_PAIR_SELECT,pass?c:b,0);
        x->slots[3]=kfg_ref(KFG_ROLE_STATS,b,0);
        x->nslots=4;
        for(int i=0;i<2;++i){
            x->params.src_size[i]=(int)asz[i];
            x->params.full_size[i]=(int)size[i];
            x->params.scale[i]=(float)size[i]/(float)asz[i];
        }
        x->params.t=t;
        x->params.lambda=ratio;
        x->params.flags=kfg_transfer_flags(transfer)|KFG_FLAG_BRIDGE;
        kfg_set_domain(x,pass?size:blocks,8,8);
    }
}

// An available full field supports the remaining in-between phase. The
// backward vector is anchored at the newest real endpoint, hence t-1.
static inline void kfg_settle_output(kfg_plan *p,uint32_t w,uint32_t h,
                                      uint32_t b,uint32_t c,float t,int transfer) {
    kfg_predict_output(p,w,h,b,c,t,transfer);
    p->pass[0].params.flags|=KFG_FLAG_BRIDGE;
    p->pass[0].params.level=1;
}

// One interval in display slots, shared by the two endpoint filters.
// Never write into a source ring texture. A filtered native stays a
// native for cadence and telemetry and is never fed to motion analysis.
static inline void kfg_expose_output(kfg_plan *p,uint32_t w,uint32_t h,
                                      uint32_t a,uint32_t b,int slots,int transfer) {
    kfg_predict_output(p,w,h,a,b,0.f,transfer);
    p->pass[0].params.flags|=KFG_FLAG_EXPOSE_REAL;
    p->pass[0].params.radius=slots;
}

// Append one bidirectional selection and its two repair passes.
// Ping-pong B and the retired ring slot. Never overwrite A or use the
// unallocated global SELECT scratch in the Gamescope integration.
static inline void kfg_append_pair_selection(kfg_plan *p,uint32_t w,uint32_t h,
                                            uint32_t a,uint32_t b,uint32_t spare) {
    uint32_t sz[2];
    kfg_analysis_size(w,h,sz);
    const uint32_t first=p->n;
    kfg_plan_selection(p,sz[0],sz[1],a,b,b,.5f,KFG_FLAG_PAIR,
                       kfg_ref(KFG_ROLE_PAIR_SELECT,b,0));
    for(uint32_t i=first;i<p->n;++i){
        kfg_pass *x=&p->pass[i];
        if(x->dst.role==KFG_ROLE_SELECT)
            x->dst=kfg_ref(KFG_ROLE_PAIR_SELECT,x->dst.ring?spare:b,0);
        if(x->slots[2].role==KFG_ROLE_SELECT)
            x->slots[2]=kfg_ref(KFG_ROLE_PAIR_SELECT,x->slots[2].ring?spare:b,0);
    }
}

// At all refresh rates one measured A/B field lives until B retires. There is no
// velocity dispatch, extrapolation or replacement between the thirds.
static inline void kfg_interpolate_analyze(kfg_plan *p,uint32_t w,uint32_t h,
                                           uint32_t a,uint32_t b,uint32_t spare,
                                           int paired,int seed,const kfg_tuning *tune) {
    kfg_plan_flow(p,w,h,a,b,b,paired,seed,tune);
    if(!paired)return;
    uint32_t asz[2];
    kfg_analysis_size(w,h,asz);
    kfg_pair_oracle(p,a,b,seed,tune,asz);
    const uint32_t first=p->n;
    kfg_append_pair_selection(p,w,h,a,b,spare);
    // Compare the halves of the matching window separately so one
    // occluded side cannot veto a hand or sight on the other side.
    if(tune->transfer==KFG_TRANSFER_SDR)
        for(uint32_t i=first;i<p->n;++i)p->pass[i].params.flags|=KFG_FLAG_VARIABLE_INTERVAL;
}

// Resolve disputed edges against the forward and backward flows of THIS
// pair. Give the warp read-only access to the matching level-2 flow.
// HDR retains the existing colour and visibility path.
static inline void kfg_interpolate_generate(kfg_plan *p,uint32_t w,uint32_t h,
                                            uint32_t a,uint32_t b,float phase,int transfer) {
    int flags=kfg_transfer_flags(transfer);
    if(transfer==KFG_TRANSFER_SDR)flags|=KFG_FLAG_VARIABLE_INTERVAL;
    kfg_plan_generate(p,w,h,a,b,b,phase,flags);
}


static inline void kfg_suspend_oracle(kfg_plan *p){
    for(uint32_t i=0;i<p->n;++i)
        if(p->pass[i].shader==KFG_SHADER_STATS)
            p->pass[i].params.flags&=~KFG_FLAG_ORACLE;
}

// The cut_threshold push constant is unused by WARP. A correction
// controls the camera ray only and cannot exceed either real pose.
static inline void kfg_pair_draw(kfg_plan *p,uint32_t w,uint32_t h,
                                 uint32_t a,uint32_t b,float phase,int transfer,
                                 float shift,unsigned ticks,int paused){
    kfg_interpolate_generate(p,w,h,a,b,phase,transfer);
    kfg_params *x=&p->pass[p->n-1].params;
    x->cut_threshold=(transfer==KFG_TRANSFER_SDR && phase+shift>0.f && phase+shift<1.f)?shift:0.f;
    if(paused)x->flags|=KFG_FLAG_CANOPY_PAUSE;
    else if(transfer==KFG_TRANSFER_SDR)x->radius=(int)ticks;
}

// Hybrid path for higher refresh rates. Velocity follows presentation.
static inline void kfg_current_pair(kfg_plan *p,uint32_t w,uint32_t h,
                                    uint32_t a,uint32_t b,uint32_t spare,int transfer) {
    p->n=0;
    kfg_append_pair_selection(p,w,h,a,b,spare);
    kfg_plan warp;
    kfg_plan_generate(&warp,w,h,a,b,b,.5f,kfg_transfer_flags(transfer));
    p->pass[p->n++]=warp.pass[warp.n-1];
}
