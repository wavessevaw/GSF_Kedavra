// SPDX-License-Identifier: GPL-3.0-or-later
#include "pulse_trajectory.hpp"
struct Report { unsigned n=0,used=0,braked=0;double baseline=0,adaptive=0; };
static Report run(View v,int lag,bool frozen=false){
    Intent i;
    Report r;
    int a=0;
    // 2,3,4,5-slot input gaps, visual observation at b. During
    // evaluation each forecast is scored before its target arrives.
    int period=3;
    for(int t=0;t<=3600;t++){
        i.sample(at(t),controls(v,t));
        if(t!=a+period)continue;
        auto y=integrate(v,a,t,lag);
        KfgPulse3 snapshot;
        if(frozen && t>=900)snapshot=i.joint;
        i.observe(at(a),at(t),y[0],y[1],.58f*y[0],.58f*y[1],false,
                  KfgPulse3::dot(y,y)<.001f,-y[0],-y[1],2.f*y[2],0);
        // In the independent holdout keep only the just-observed inputs.
        // Freeze all regressions, lag validation scores and normal matrices.
        if(frozen && t>=900)for(int n=0;n<KfgPulse3::lags;n++){
            auto basis=i.joint.model[n].prior;
            i.joint.model[n]=snapshot.model[n];
            i.joint.model[n].prior=basis;
        }
        auto count=i.jointPairs;
        i.observe(at(a),at(t),76,0,50,0,false,false);
        assert(i.jointPairs==count); // repeated analyses cannot train
        if(t>=910){
            float scale=i.projectionScale(at(a),at(t),1.f/period);
            assert(scale>=.199f && scale<=1.101f);
            auto truth=integrate(v,t,t+1,lag);
            for(float &q:y)q/=period;
            r.n++;r.used+=scale!=1.f;r.braked+=scale<1.f;
            r.baseline+=error(y,truth,1.f);
            r.adaptive+=error(y,truth,scale);
            if(scale!=1){
                auto guarded=i;
                const auto maxObserved=Intent::lagStep*i.joint.best;
                if(maxObserved<at(t)-at(a))
                    assert(guarded.projectionScale(at(a),at(t),1.f)==1.f);
                Pad p{};p.lt=.8f;
                guarded.sample(at(t+1),p);
                assert(guarded.projectionScale(at(a),at(t),1.f/period)==1.f);
                assert(i.projectionScale(at(a-1),at(t),1.f/period)==1.f);
                assert(i.projectionScale(at(a),at(t),0)==1.f);
                assert(i.projectionScale(at(a),at(t),std::numeric_limits<float>::quiet_NaN())==1.f);
                guarded=i;
                guarded.sample(at(t+9),{});
                assert(guarded.projectionScale(at(a),at(t),1.f/period)==1.f);
                guarded=i;
                guarded.sample(at(t+1),{});
                guarded.observe(at(t),at(t+1),0,0,0,0,true,true);
                assert(!guarded.count && guarded.joint.best<0);
            }
        }
        a=t;period=2+(t/23)%4;
    }
    printf("%d,%d,%u,%u,%u,%.5f,%.5f\n",int(v),lag,r.n,r.used,r.braked,
           std::sqrt(r.baseline/r.n),std::sqrt(r.adaptive/r.n));
    return r;
}
int main(){
    static_assert(sizeof(KfgPulse3)<32768);
    printf("Pulse3_bytes=%zu Intent_bytes=%zu\n",sizeof(KfgPulse3),sizeof(Intent));
    puts("view,lag,samples,applied,brakes,rms_visual,rms_joint");
    for(View v:{Rotate,Forward,Combine,Unrelated})for(int lag:{2,4,7}){
        auto r=run(v,lag);
        if(v==Unrelated)assert(r.used==0);
        else assert(r.used>30 && r.braked>10 && r.adaptive<r.baseline);
    }
    puts("frozen holdout (weights as of tick 899)");
    for(View v:{Rotate,Forward,Combine,Unrelated}){
        auto r=run(v,4,true);
        if(v==Unrelated)assert(r.used==0);
        else assert(r.used>30 && r.braked>10 && r.adaptive<r.baseline);
    }
    Intent idle;
    idle.sample(at(0),{});
    idle.sample(at(3),{});
    idle.observe(at(0),at(3),45,0,31,0,false,false,-45,0);
    assert(idle.jointPairs==0);
    Intent constant;
    for(int t=0;t<=480;t++){
        constant.sample(at(t),{{.8f,0,0,-.8f}});
        if(t && !(t%3)){
            constant.observe(at(t-3),at(t),45,0,31,0,false,false,-45,0,15,0);
            assert(constant.projectionScale(at(t-3),at(t),.33f)==1.f);
        }
    }
}
