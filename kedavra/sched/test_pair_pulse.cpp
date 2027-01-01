// SPDX-License-Identifier: GPL-3.0-or-later
#include "pulse_trajectory.hpp"
// No future endpoint enters the estimator. Integrate the same independently
// defined camera motion over each sub-interval to score retiming errors.
int main(){
    for(View view:{Rotate,Forward,Combine,Unrelated}){
        unsigned adjustments=0,count=0,fromJoint=0;
        double before=0,after=0;
        for(int lag:{0,2,4,6}){
            Intent m;
            int first=0, period=3,index=0;
            for(int t=0;t<=3600;t++){
                m.sample(at(t),controls(view,t));
                if(t-first!=period)continue;
                auto y=integrate(view,first,t,lag);
                m.observe(at(first),at(t),y[0],y[1],.58f*y[0],.58f*y[1],false,
                        KfgPulse3::dot(y,y)<.001f,-y[0],-y[1],2.f*y[2],0);
                if(t>900){
                    float last=0;
                    for(int j=1;j<period;j++){
                        float phase=float(j)/period;
                        auto prior=m.jointUses;
                        float change=m.pairShift(at(first),at(t),phase);
                        float updated=phase+change;
                        assert(updated>last && updated<1.f && std::abs(change)<=.07501f);
                        last=updated;
                        auto target=integrate(view,first,first+j,lag);
                        before+=error(y,target,phase);
                        after+=error(y,target,updated);
                        ++count;
                        adjustments+=change!=0;fromJoint+=m.jointUses>prior;
                        if(change!=0){
                            auto frozen=m;
                            frozen.sample(at(t+1),{{-1,1,1,-1}});
                            assert(frozen.pairShift(at(first),at(t),phase)==change);
                            frozen.sample(at(t+2),{{},1.f,1.f});
                            assert(!frozen.pairShift(at(first),at(t),phase));
                            assert(!m.pairShift(at(first),at(t+1),phase));
                            assert(!m.pairShift(at(first),at(t),1));
                        }
                    }
                }
                first=t;period=2+(++index%4);
            }
            assert(!m.leadSamples && !m.braked);
        }
        printf("view=%d samples=%u shifts=%u joint=%u rms=%.5f -> %.5f\n",
               int(view),count,adjustments,fromJoint,sqrt(before/count),sqrt(after/count));
        if(view!=Unrelated)assert(fromJoint && after<before);
        else assert(!fromJoint && !adjustments);
    }
}
