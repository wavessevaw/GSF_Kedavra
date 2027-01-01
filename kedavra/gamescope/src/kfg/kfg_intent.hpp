// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include "kfg_pulse3.hpp"

// All times are CLOCK_MONOTONIC nanoseconds. No controller coordinates
// leave this process. Pulse can retime an observed camera
// trajectory. A verified ray may advance at presentation. Raw real frames stay unmodified.
struct KfgIntent {
    using Ns = uint64_t;
    static constexpr Ns ms = 1000000, lagStep = 11111111;
    struct Pad {
        std::array<float,4> axis{}; // RX, RY, X, Y
        float lt=0, rt=0;
    };
    struct Sample { Ns stamp; Pad pad; };
    static constexpr int history=192, delays=9;
    std::array<Sample,history> samples{};
    unsigned head=0, count=0;
    Ns lastPair=0, blockedUntil=0, lastActive=0;
    bool aiming=false, firing=false;

    // Exponentially weighted regression through zero. A second, centred
    // correlation prevents an unmoving stick and constant pan from training.
    struct Fit {
        float n=0,x=0,y=0,xx=0,xy=0,yy=0,changes=0,prev=0;
        void add(float u,float v) {
            constexpr float a=.966f;
            changes=a*changes+float(n>0 && std::abs(u-prev)>.075f);
            prev=u;
            n=a*n+1; x=a*x+u; y=a*y+v;
            xx=a*xx+u*u; xy=a*xy+u*v; yy=a*yy+v*v;
        }
        float score() const {
            if(n<11 || changes<2.8f || xx<.5f || yy<n*4.f)return 0;
            float a=xx-x*x/n,b=yy-y*y/n,c=xy-x*y/n;
            if(a<n*.005f || b<n*.6f)return 0;
            return std::clamp(std::min(c*c/(a*b),xy*xy/(xx*yy)),0.f,1.f);
        }
    };
    Fit fits[4][2][delays]{};
    struct Choice {
        int axis=0, curve=0, lag=0;
        float confidence=0, gain=0, mean=0;
    } use;
    // A held right stick has zero variance. It still supplies direction
    // and a usable release edge from the very first visual interval.
    struct Pulse {
        float dx=0,dy=0,level=0;
        int lag=0;
        Ns interval=0;
        float along(const Pad &p) const {return dx*p.axis[0]+dy*p.axis[1];}
    } pulse;
    bool continuous=false;
    uint64_t turns=0;
    // Display-space only. No raw control coordinates leave the process.
    // Lead is in panel ticks, not in fractions of a variable length pair.
    float lead=0;
    uint64_t leadSamples=0;
    float cameraLead(Ns now, Ns period, bool supported, unsigned delay) {
        if(!supported || !count || !continuous || aiming || firing ||
           !period || now<blockedUntil || now<back(0).stamp ||
           now-back(0).stamp>period || now<lastPair || now-lastPair>6*period ||
           (use.confidence>.15f && use.axis>=2)){
            lead=0;return 0;
        }
        const Pad &p=back(0).pad;
        float along=pulse.along(p);
        float side=std::abs(pulse.dx*p.axis[1]-pulse.dy*p.axis[0]);
        if(side>.13f || along<.12f || pulse.level<.25f ||
           std::abs(p.axis[2])>.25f || std::abs(p.axis[3])>.25f){
            lead=0;return 0;
        }
        // Only a corroborated, sustained view turn may consume a small
        // part of a display tick. Retain margin for a sudden stop.
        float target=std::clamp((delay==2?.19f:.095f)*along/pulse.level,0.f,delay==2?.26f:.13f);
        lead+=std::clamp(target-lead,-.07f,.04f);
        ++leadSamples;
        return lead;
    }
    KfgPulse3 joint;
    uint64_t jointUses=0,jointPairs=0;
    unsigned trained=0;
    uint64_t retimed=0, braked=0;

    void clear() {
        // Preserve only aggregate counters for this Gamescope process.
        if(count || lastPair || lastActive){
            auto a=retimed,b=braked,c=turns,d=leadSamples;
            auto u=jointUses,n=jointPairs;
            *this=KfgIntent{};
            jointUses=u; jointPairs=n;
            retimed=a; braked=b; turns=c; leadSamples=d;
        }
    }
    const Sample& back(unsigned i) const {
        return samples[(head+history-i-1)%history];
    }
    static bool validFloat(float v) {
        uint32_t bits;
        std::memcpy(&bits,&v,sizeof(bits));
        return (bits&0x7f800000u)!=0x7f800000u;
    }
    void sample(Ns now, Pad pad) {
        if(count && (now<=back(0).stamp || now-back(0).stamp>65*ms))clear();
        for(float &v:pad.axis){
            if(!validFloat(v) || std::abs(v)>1.01f){clear();return;}
            if(std::abs(v)<.075f)v=0;
            else lastActive=now;
        }
        if(!validFloat(pad.lt) || !validFloat(pad.rt)){clear();return;}
        // Don't assume either trigger maps to a particular action. Zoom
        // changes sensitivity and firing can produce uncommanded recoil.
        bool a=pad.lt>(aiming?.10f:.20f), f=pad.rt>(firing?.10f:.20f);
        if(count && (aiming!=a || firing!=f)){
            use={}; pulse={}; joint.best=-1; joint.confidence=0;
            blockedUntil=now+180*ms;
        }
        aiming=a; firing=f;
        samples[head]={now,pad};
        head=(head+1)%history;
        count=std::min(count+1,unsigned(history));
    }
    // Integrate zero-order held *effective* axes, with uneven sample spacing.
    // The pair is displaced by the candidate input-to-latch lag. Only
    // intervals covered by past samples can be used, even on a missed flip.
    bool average(Ns a,Ns b,int lag,Pad& linear,Pad& quad) const {
        Ns offset=lag*lagStep;
        if(!count || a<=offset || b<=a || b-offset>back(0).stamp ||
           a-offset<back(count-1).stamp)return false;
        Ns t=b-offset,from=a-offset;
        float inv=1.f/float(b-a);
        for(unsigned i=0;i<count && t>from;i++){
            auto &s=back(i);
            if(s.stamp>=t)continue;
            Ns l=std::max(s.stamp,from);
            float w=float(t-l)*inv;
            for(int j=0;j<4;j++){
                float v=s.pad.axis[j];
                linear.axis[j]+=w*v;
                quad.axis[j]+=w*v*std::abs(v);
            }
            t=l;
        }
        return t==from;
    }
    // The global *backward* field points right on a right pan, and
    // down on a downward pan. Test the 2-D direction, including diagonals,
    // before using the magnitude. Never infer pixels/second from a preset
    // sensitivity. The short prior accounts for rendering a latched input.
    // Once enough *varying* input exists the fitted lag takes precedence.
    void direct(Ns a,Ns b,float x,float y) {
        float length=std::sqrt(x*x+y*y);
        if(length<2.f)return;
        Pulse p{x/length,y/length};
        for(int lag : {2,0}) {
            if(a<=lag*lagStep)continue;
            Ns l=a-lag*lagStep,r=b-lag*lagStep;
            if(l<back(count-1).stamp)continue;
            float total=0;
            unsigned hits=0;
            Ns t=r;
            for(unsigned i=0;i<count && t>l;i++){
                auto &s=back(i);
                if(s.stamp>=t)continue;
                Ns start=std::max(l,s.stamp);
                float forward=p.along(s.pad);
                float side=p.dx*s.pad.axis[1]-p.dy*s.pad.axis[0];
                if(forward<.12f || std::abs(side)>.42f*forward)break;
                total+=float(t-start)*forward;
                ++hits;
                t=start;
            }
            if(t!=l || hits<2)continue;
            p.level=total/float(r-l);
            if(p.level<.18f)continue;
            p.lag=lag;
            p.interval=b-a;
            pulse=p;
            ++turns;
            break;
        }
    }

    bool jointAverage(Ns a,Ns b,int lag,KfgPulse3::X &out) const {
        const Ns dt=lag*lagStep;
        if(!count || a<=dt || b<=a || b-dt>back(0).stamp ||
           a-dt<back(count-1).stamp || a-dt<blockedUntil)return false;
        Ns t=b-dt,from=a-dt;
        float inv=1.f/float(b-a);
        for(unsigned i=0;i<count && t>from;i++){
            const Sample &s=back(i);
            if(s.stamp>=t)continue;
            Ns l=std::max(s.stamp,from);
            KfgPulse3::integrate(out,s.pad.axis,float(t-l)*inv);
            t=l;
        }
        return t==from;
    }
    void jointObserve(Ns a,Ns b,float x,float y,float zoom,float spin,bool quiet,bool lens,
                      float forwardX,float forwardY){
        // An idle controller supplies no training signal. Keep the recent
        // release in the window long enough to learn the slowest response.
        if(!lastActive || (quiet && a>lastActive && a-lastActive>lagStep*KfgPulse3::lags+65*ms))
            return;
        if(aiming || firing || !validFloat(zoom) || !validFloat(spin) ||
           std::abs(zoom)>=96.f || x*x+y*y>220.f*220.f)return;
        if(!quiet){
            if(std::abs(spin)>std::max(1.5f,.35f*std::abs(zoom)))return;
            if(!lens && x*x+y*y>=4.f){
                if(!validFloat(forwardX) || !validFloat(forwardY))return;
                float ex=x+forwardX,ey=y+forwardY;
                if(ex*ex+ey*ey>.04f*(x*x+y*y))return;
            }
        }
        float unit=quiet?0.f:float(lagStep)/float(b-a);
        // Radial motion evaluated halfway from centre to image boundary.
        KfgPulse3::Y measured{x*unit,y*unit,.5f*zoom*unit};
        float strength=KfgPulse3::dot(measured,measured);
        bool permit=strength>1.f && (lens || std::abs(zoom)>=2.f);
        float keep=std::exp(-float(b-a)/1600000000.f);
        KfgPulse3::X past{};
        bool havePast=false,observed=false;
        for(int lag=KfgPulse3::lags;lag>=0;--lag){
            KfgPulse3::X xnow{};
            if(!jointAverage(a,b,lag,xnow)){havePast=false;continue;}
            if(havePast){
                observed=true;
                KfgPulse3::acceleration(xnow,past);
                joint.consider(lag,xnow,measured,keep,permit);
            }
            past=xnow;
            havePast=true;
        }
        if(!observed)return;
        joint.start=a; joint.end=b;
        ++jointPairs;
    }
    // Estimate a *fraction of observed displacement* inside A..B. Do
    // not sample any pad interval newer than B. Both half-velocities
    // must support the measured displacement, including left-stick zoom.
    float pairShift(Ns a,Ns b,float t) {
        if(!count || !a || a>=b || b!=lastPair || a<blockedUntil ||
           aiming || firing || b-a>80*ms || b-a<10*ms ||
           !(t>0 && t<1) || back(0).stamp<b || back(0).stamp-b>80*ms)return 0;
        float window=4.f*t*(1.f-t);
        if(joint.best>=0 && joint.start==a && joint.end==b){
            const auto &m=joint.model[joint.best];
            auto estimate=[&](Ns l,Ns r,KfgPulse3::Y &v){
                KfgPulse3::X x{},past{};
                if(!jointAverage(l,r,joint.best,x) ||
                   !jointAverage(l,r,joint.best+1,past))return false;
                KfgPulse3::acceleration(x,past);
                if(m.leverage(x)>1.75f)return false;
                v=m.predict(x);
                return true;
            };
            KfgPulse3::Y u{},v{};
            Ns mid=a+(b-a)/2;
            if(!estimate(a,mid,u) || !estimate(mid,b,v))return 0;
            const auto &y=joint.measured;
            float uu=KfgPulse3::dot(u,y),vv=KfgPulse3::dot(v,y);
            float yy=KfgPulse3::dot(y,y);
            if(!(yy>1 && uu>0 && vv>0) || std::abs(.5f*(uu+vv)-yy)>.27f*yy ||
               KfgPulse3::dot(u,v)<.7f*std::sqrt(KfgPulse3::dot(u,u)*KfgPulse3::dot(v,v)))
                return 0;
            float contrast=uu-vv;
            if(contrast*contrast<yy*m.errors/m.mass)return 0;
            float d=std::clamp(.5f*contrast/(uu+vv),-.075f,.075f)*
                    std::clamp((joint.confidence-.81f)/.14f,0.f,1.f);
            if(std::abs(d)<.008f)return 0;
            ++jointUses;++retimed;
            return d*window;
        }
        // Direct right-stick and per-axis correlations also use A..B.
        if(use.confidence<.15f && !continuous)return 0;
        return window*std::clamp(correction(a,b,.5f,false),-.075f,.075f);
    }
    // Scale only a supported projection. A held input can predict a delayed
    // response, but no interpolation of the controller into the future.
    float projectionScale(Ns a,Ns b,float phase){
        if(!count || joint.best<0 || joint.start!=a || joint.end!=b || lastPair!=b ||
           aiming || firing || a<blockedUntil || b<=a || b-a>80*ms ||
           !validFloat(phase) || phase<=0 || phase>1.f ||
           back(0).stamp<b || back(0).stamp-b>80*ms)return 1.f;
        Ns t=b+Ns(double(b-a)*phase);
        KfgPulse3::X now{},past{};
        if(!jointAverage(b,t,joint.best,now) || !jointAverage(b,t,joint.best+1,past))return 1.f;
        KfgPulse3::acceleration(now,past);
        float scale=joint.scale(now);
        if(scale!=1.f)++jointUses;
        return scale;
    }
    void observe(Ns a,Ns b,float x,float y,float lensX,float lensY,bool cut,bool quiet,
                 float forwardX=0,float forwardY=0,float zoom=0,float spin=0) {
        if(!count || b<=lastPair || b>back(0).stamp)return;
        if(cut){clear();return;}
        Pulse prior=pulse;
        bool linked=lastPair==a;
        lastPair=b; use={}; pulse={}; continuous=false;
        joint.best=-1; joint.confidence=0;
        if(a>=b || b-a<10*ms || b-a>80*ms || a<blockedUntil ||
           !validFloat(x) || !validFloat(y) ||
           !validFloat(lensX) || !validFloat(lensY))return;
        jointObserve(a,b,x,y,zoom,spin,quiet,lensX*lensX+lensY*lensY>1.f,forwardX,forwardY);
        // The lens fit requires spatially distributed support (stats.comp).
        // Account for ignored controls on a still camera as negative evidence.
        bool still=quiet || std::max(std::abs(x),std::abs(y))<1.5f;
        if(!still) {
            if(x*x+y*y>220.f*220.f)return;
            bool lens=lensX*lensX+lensY*lensY>1.f;
            // Flat camera translations may not have a perspective fit.
            // In that case require consistent forward AND backward flow.
            float ex=x+forwardX,ey=y+forwardY;
            if(!lens && !(validFloat(ex) && validFloat(ey) &&
                          ex*ex+ey*ey<.04f*(x*x+y*y)))return;
            direct(a,b,x,y);
            continuous=linked && lens && prior.level>.25f && pulse.level>.25f &&
                prior.dx*pulse.dx+prior.dy*pulse.dy>.97f &&
                std::abs(prior.level-pulse.level)<.15f;
            if(!lens)return;
        }
        float unit=float(lagStep)/float(b-a);
        float speed[2]={still?0:x*unit,still?0:y*unit};
        int dominant=std::abs(y)>std::abs(x);
        bool aligned=!still && std::abs(speed[dominant])>=2.f &&
                      std::abs(speed[1-dominant])<.46f*std::abs(speed[dominant]);
        Choice best[2]{};
        float scores[2]{};
        for(int lag=0;lag<delays;++lag){
            Pad u[2]{};
            if(!average(a,b,lag,u[0],u[1]))continue;
            for(int j=0;j<4;j++)for(int k=0;k<2;k++){
                Fit &fit=fits[j][k][lag];
                const float v=u[k].axis[j];
                fit.add(v,speed[j%2]);
                if(!aligned || (j%2)!=dominant || std::abs(v)<.11f)continue;
                float r=fit.score();
                if(r<.86f || r<=scores[j/2])continue;
                float slope=fit.xy/fit.xx;
                float error=std::abs(slope*v-speed[dominant]);
                if(error>std::max(.85f,.24f*std::abs(speed[dominant])))continue;
                best[j/2]={j,k,lag,std::clamp((r-.86f)/.12f,0.f,1.f),slope,v};
                scores[j/2]=r;
            }
        }
        if(!still)++trained;
        // A vehicle turn and camera stick can be correlated for a while.
        // If both explain the observed displacement don't guess which steers.
        if(std::abs(scores[0]-scores[1])>.045f)
            use=best[scores[1]>scores[0]];
    }
    // A timing change is only useful for a *change* in stick speed.
    // Integrate over displayed time, not the most recent raw axis alone.
    // Bound the less certain early estimate more tightly than a measured fit.
    float pulseCorrection(Ns a,Ns b,float phase,bool project,bool live) {
        if(pulse.level==0)return 0;
        auto segment=[&](Ns l,Ns r,float &out) {
            Pad u{},q{};
            if(!average(l,r,pulse.lag,u,q))return false;
            out=pulse.along(u);
            return std::abs(pulse.dx*u.axis[1]-pulse.dy*u.axis[0])<.12f+.25f*std::abs(out);
        };
        Ns h=Ns(double(b-a)*phase);
        float first=0,second=0;
        if(project) {
            // The interval average is delayed. Until a lag is learned,
            // a new, collinear release can already shorten the first
            // missing slot after two agreeing visual pairs. Ignore
            // lateral motion and never add or reverse displacement.
            const Pad &p=back(0).pad;
            float now=pulse.along(p);
            float side=std::abs(pulse.dx*p.axis[1]-pulse.dy*p.axis[0]);
            float brake=0;
            // Do not apply a fresh edge to an older *buffered* view.
            // There only time-aligned input may shorten the projection.
            if(live && continuous && !aiming && !firing && back(0).stamp>=b &&
               back(0).stamp-b<=52*ms && side<.10f &&
               std::abs(p.axis[2])<.20f && std::abs(p.axis[3])<.20f &&
               now<.12f*pulse.level)
                brake=now<-.28f*pulse.level?.72f:.38f;
            if(segment(b,b+h,first) && first<.74f*pulse.level && pulse.level-first>=.12f)
                brake=std::max(brake,.52f*std::clamp(1.f-first/pulse.level,0.f,1.f));
            if(brake>0)++braked;
            return -brake;
        }
        if(!segment(a,a+h,first) || !segment(a+h,b,second) ||
           std::min(first,second)<0 || std::abs(first-second)<.095f)return 0;
        float level=phase*first+(1-phase)*second;
        if(level<.12f || level>1.85f*pulse.level)return 0;
        // The arrival bridge still reads the PREVIOUS motion field.
        // Match the permitted scale of turnGain() in kfg_velocity.comp.
        // A near-stop below that domain cannot be retimed as a faster pan.
        if(lastPair==a) {
            float scale=(level*float(b-a))/(pulse.level*float(pulse.interval));
            if(scale<=.38f || scale>=2.8f)return 0;
        }
        float shift=phase*(first/level-1.f);
        float bound=std::min(.095f,.32f*std::min(phase,1-phase));
        ++retimed;
        return std::clamp(.65f*shift,-bound,bound);
    }
    // Signed scalar sent through the warp's otherwise unused cut_threshold.
    // Projection: negative fractional horizon change. Interpolation:
    // correction to the linear phase. Zero leaves visual timing unchanged.
    float correction(Ns a,Ns b,float phase,bool project,bool live=false) {
        if(!count || !lastPair || a>=b ||
           b-a>80*ms || a<blockedUntil || !(phase>0 && phase<1) ||
           (project?lastPair!=b:(lastPair!=a && lastPair!=b)) ||
           back(0).stamp-lastPair>85*ms)return 0;
        if(use.confidence<.15f)return pulseCorrection(a,b,phase,project,live);
        auto mean=[&](Ns l,Ns r,float &v){
            Pad u[2]{};
            if(!average(l,r,use.lag,u[0],u[1]))return false;
            v=u[use.curve].axis[use.axis];
            return true;
        };
        // An excellent correlation can still hide enough inertia to
        // invalidate a small timing correction. Measure unexplained camera
        // speed in the same units as the proposed speed difference.
        const Fit &fit=fits[use.axis][use.curve][use.lag];
        float residual=std::sqrt(std::max(0.f,(fit.yy-use.gain*fit.xy)/fit.n));
        float v=0;
        if(project){
            // A release/reversal brakes only supported camera pixels.
            // Never project through a reversal or outrun the next bridge.
            if(!mean(b,b+Ns(double(b-a)*phase),v))return 0;
            float ratio=v/use.mean;
            if(ratio>=.90f || std::abs((use.mean-v)*use.gain)<=residual)return 0;
            ++braked;
            return -.90f*use.confidence*std::clamp(1.f-ratio,0.f,1.f);
        }
        float first=0,second=0;
        Ns t=a+Ns(double(b-a)*phase);
        if(!mean(a,t,first) || !mean(t,b,second) || first*second<0)return 0;
        // A two-sided correction must clear both endpoints' noise budget.
        if(std::abs((first-second)*use.gain)<=2*residual)return 0;
        float avg=first*phase+second*(1-phase);
        if(std::abs(avg)<.11f || avg*use.mean<=0 ||
           std::abs(avg/use.mean-1.f)>.58f)return 0;
        // Fraction of the measured angular displacement reached at phase t.
        float delta=phase*(first/avg-1.f);
        if(std::abs(delta)<.018f)return 0;
        float limit=std::min(.15f,.44f*std::min(phase,1-phase));
        ++retimed;
        return std::clamp(delta,-limit,limit)*use.confidence;
    }
};
