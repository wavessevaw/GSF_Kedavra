// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "kfg_forecast.hpp"
#include "kfg_vector_weights.hpp"
// Vector: two logical time lines. Coordinates are measured in display ticks;
// the GPU samples real colour and motion only. A midpoint evaluates a segment
// of two virtual poses, not pixels generated from already generated pixels.
struct KfgVector {
    using F=KfgForecast;
    using P=F::Phase;
    using Step=F::Step;
    using Pair=F::Pair;
    static bool enabled(unsigned hz,unsigned cap){
        return (hz==90 || hz==80) && 2*cap==hz;
    }
    struct Velocity {float x=0,y=0;unsigned dt=0;int mode=0;};
    Velocity v{},w{},u{};
    uint64_t evidence=0, source=0;
    int64_t epoch=-1, nextSlot=-1;
    unsigned lag=1, wide=0, narrow=0;
    bool started=false, between=false, fallback=false, assisted=false, live=false, projecting=false;
    float next=0, priorT=0, requested=0;
    unsigned inferred=0;
    void clearMotion(){v=w=u={};evidence=0;nextSlot=-1;next=priorT=0;}
    void observe(const Pair &p,unsigned span){
        if(!p.ready() || evidence==p.seq)return;
        if(!span || p.cut || p.quiet || (!p.radial() && !F::Motion::fit(p))){
            clearMotion();evidence=p.seq;return;
        }
        Velocity q=p.radial()?Velocity{p.zoom/span,0,span,2}:
                               Velocity{p.x/span,p.y/span,span,1};
        if(v.mode!=q.mode || v.x*q.x+v.y*q.y<=0)clearMotion();
        u=w;w=v;v=q;evidence=p.seq;
    }
    // Predict the ratio of future mean velocity to the latest observation.
    // Fit only changes *along* the observed ray, never hallucinate direction.
    float predict(float h) {
        if(h<=0 || !u.dt || !w.dt || !v.dt || !v.mode)return h;
        const float sq=v.x*v.x+v.y*v.y;
        if(!(sq>4 && sq<6400))return h;
        float speed=std::sqrt(sq);
        float change=std::clamp(1-(w.x*v.x+w.y*v.y)/sq,-2.f,1.f);
        float strength=std::clamp((std::abs(change)-.045f)/.12f,0.f,1.f);
        if(strength==0)return h;
        float dx=w.x-u.x,dy=w.y-u.y;
        float x[8]={change,std::clamp((dx*v.x+dy*v.y)/sq,-2.f,2.f),
                    std::clamp((w.x*v.y-w.y*v.x)/sq,-1.f,1.f),
                    std::min(std::sqrt(dx*dx+dy*dy)/speed,2.f),
                    std::min(speed/48,1.5f),h,v.dt/5.f,w.dt/5.f};
        float y=kfg_vector_model::bias;
        for(auto &a:kfg_vector_model::weights){
            float b=a[8];
            for(int i=0;i<8;i++)b+=a[i]*x[i];
            y+=a[9]*std::max(0.f,b);
        }
        ++inferred;
        return h*(1+strength*(std::clamp(y,.12f,1.08f)-1));
    }
    // An A descriptor is tied to a real pair, expires at the next source
    // and is never added to velocity history. A late real image supersedes it.
    float segment(int64_t slot,float t,float stride){
        if(!between){
            float at=nextSlot==slot?next:predict(t);
            nextSlot=-1;
            return at;
        }
        float left=std::max(0.f,t-stride);
        if(priorT>0)left=priorT;
        float right=std::clamp(nextSlot==slot+1?next:predict(std::min(1.f,t+stride)),left,.97f);
        next=right;nextSlot=slot+1;
        return .5f*(left+right);
    }
    // The correction acts on time, so projective camera, radial transport
    // and the independent field see one consistent bounded horizon.
    float adjust(Step &s,float pulse,float joint){
        if(s.phase!=P::Project)return pulse;
        projecting=true;
        float scale=joint<1.f?std::min(joint,1.f+pulse):pulse<0?1.f+pulse:joint;
        assisted=std::abs(scale-1.f)>.0001f;
        float h=std::clamp(F::horizon(s)*scale,priorT,.97f);
        priorT=h;
        s.ratio=h;s.den=4096;s.num=std::clamp(unsigned(h*4096+.5f),1u,3973u);
        return 0.f;
    }
    Step plan(F &f,int64_t slot,uint64_t id,unsigned hz,bool arrival,bool adjacent,
              const Pair &p,bool room,bool &fresh) {
        live=true;fresh=false;assisted=false;projecting=false;fallback=false;requested=0;
        Step hold{P::Repeat};
        if(epoch<0)epoch=slot+1;
        between=((slot-epoch)%2)!=0;
        if(!arrival && (slot<=f.last || id!=f.id))return hold;
        auto before=f.span;
        auto gap=slot-f.anchor;
        if(slot>f.last+1 && f.id){clearMotion();f.media={};f.due=false;}
        f.last=slot;
        if(p.ready())f.misses=0;
        observe(p,before);
        f.matrix.observe(p,before,hz);
        f.checkForecast(p);
        if(p.ready() && p.cut){f.media={};f.motion={};f.matrix={};}
        if(arrival){
            const bool connected=adjacent && f.id && id>f.id && gap>=2 && gap<=5;
            const bool pending=f.due;
            f.reference=p;f.referenceSpan=before;
            f.id=id; f.anchor=slot; f.span=connected?unsigned(gap):0;
            f.due=false; f.lateSeen=false; f.previousProjection=priorT=0;
            nextSlot=-1;f.projected=-1;source=id;
            f.motion.awaiting=f.motion.predicted;f.motion.predicted=false;
            if(!connected || f.cooldown){
                if(f.cooldown){--f.cooldown;++f.skipped;}
                clearMotion();started=false;lag=1;epoch=slot+1;
                f.delay=1;f.span=0;wide=narrow=0;f.media={};f.motion={};f.matrix={};
                fallback=true;return {P::Native};
            }
            // One display interval for a 2/3-tick source. At sustained
            // 4/5-tick cadence keep a second real-pair sample in reserve.
            // Avoid changing delay under a moving view just to hit a bin.
            wide=gap>=4?std::min(8u,wide+1):0;
            narrow=gap==2?std::min(8u,narrow+1):0;
            if(!started){
                started=true;lag=gap>=4?2:1;
                epoch=slot-gap+lag;
            }else if(p.quiet || p.cut || !before){
                if(narrow>=2)lag=1;
                if(wide>=2)lag=2;
            }
            between=((slot-epoch)%2)!=0;
            f.delay=lag;
            f.motion.fixed=lag;
            if(p.turn && !p.cut && !p.quiet && !f.matrix.conflict){
                if(!f.motion.steady)++f.locks;
                f.motion.steady=std::min(24u,f.motion.steady+1);
            }else f.motion.steady=0;
            if(gap==lag && pending){
                f.due=true;
                return {P::Carry,0,1,1.f,true};
            }
            bool canRefresh=room && !f.pauseCanopy();
            bool rapid=p.fast || p.x*p.x+p.y*p.y>=6400.f;
            bool lost=!p.ready() || p.cut || p.quiet || !before;
            bool ordered=p.valid && p.mapped && p.seq>p.completed && !f.misses;
            // Direct current-pair confirmation repairs both missed camera
            // acquisition and a reversal. It is never a mandatory GPU wait.
            fresh=canRefresh && (lost || rapid || f.matrix.conflict || !p.turn);
            if(!fresh && (lost && !ordered)){
                fallback=true;
                if(lag==2 && gap>=3 && !p.cut){
                    f.due=true;
                    return {P::Repeat,0,1,1.f,true};
                }
                return {P::Native,0,1,1.f,true};
            }
            if(gap<=lag){fresh=false;fallback=true;return {P::Native,0,1,1.f,true};}
            if(ordered)++f.queuedBridges;
            ++f.bridges;f.due=true;
            float ratio=before?std::clamp(float(gap)/before,.5f,2.5f):1.f;
            return {P::Bridge,unsigned(gap)-lag,unsigned(gap),ratio,true};
        }
        if(gap<=0 || !before || f.cooldown)return hold;
        // Precompute the first missing A pose as soon as the REAL pair
        // is ready, normally during the earlier in-pair presentation.
        // Invalidate it on a new commit. No speculative texture writes.
        if(f.due && before>=3 && nextSlot<0 && !f.media.active &&
           !f.pauseCanopy() && (F::Motion::fit(p) || p.radial())){
            nextSlot=f.anchor+lag+1;
            if((nextSlot-epoch)%2)++nextSlot;
            next=std::clamp(predict(float(nextSlot-f.anchor-lag)/before),0.f,.97f);
        }
        if(f.due){
            if(gap<lag){
                if(!p.cut && !p.quiet && (p.ready() ||
                   (p.valid && p.mapped && p.seq>p.completed && !f.slowWarp))){
                    ++f.settles;
                    return {P::Settle,before-lag+unsigned(gap),before};
                }
                fallback=true;
                if(!p.cut)return hold;
            }
            f.due=false;return {P::Native};
        }
        if(gap<=lag || gap>4 || f.slow || f.slowWarp || !f.usable(p)){
            fallback=true;return hold;
        }
        const unsigned delta=unsigned(gap)-lag;
        bool camera=F::Motion::fit(p) || p.radial();
        if((!camera && delta>1) || (delta>=2 && (f.shutterPause || f.misses)) ||
           (delta>=3 && (!w.dt || f.matrix.conflict)) ||
           (delta>=before && !w.dt)){
            fallback=true;return hold;
        }
        const float stride=1.f/before;
        requested=delta*stride;
        if(requested>1.01f){fallback=true;return hold;}
        // A locked source clock already accounts for uneven quantisation
        // of real frame arrivals. Do not treat those steps as acceleration.
        float h=!camera?std::min(.34f,requested):
                f.media.active?requested:segment(slot,requested,stride);
        h=std::clamp(h,priorT,.97f);
        if(h<=priorT+.006f){fallback=true;return hold;}
        if(p.turn){
            f.motion.issued=p.seq;f.motion.vx=p.x/before;f.motion.vy=p.y/before;
            f.motion.predicted=true;f.motion.mediaSpan=0;
        }
        ++f.projects; f.projected=slot;f.projectionSpan=before;
        return {P::Project,unsigned(h*4096+.5f),4096,h};
    }
};
