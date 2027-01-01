// SPDX-License-Identifier: GPL-3.0-or-later
// Independent delayed camera functions. No held-out future velocity or
// future sample is supplied to the production estimator.
#include "kfg_intent.hpp"
#include <cassert>
#include <cstdio>
#include <limits>
using Intent=KfgIntent;
using Pad=Intent::Pad;
using Y=KfgPulse3::Y;
constexpr uint64_t dt=Intent::lagStep;
static uint64_t at(int n){return (n+1000)*dt;}
enum View { Rotate, Forward, Combine, Unrelated };
static Pad controls(View view,int t) {
    if(t<0)return {};
    // Change the trajectory for evaluation. Includes complete stops,
    // a reversal and combined movement, with no reset of the camera.
    bool test=t>=900;
    float x=(test?t-900:t)*(test?.81f:1.f);
    float gate=test && (t%91<11)?0.f:(t/(test?73:57))%2?1.f:-1.f;
    float a=gate*(.67f*std::sin(.168f*x)+.24f*std::cos(.48f*x));
    float b=.47f*std::sin(.108f*x-.6f);
    float c=.34f*std::cos(.143f*x);
    float d=gate*(.59f*std::sin(.127f*x+.9f)-.37f*std::cos(.31f*x));
    if(test && t%91<11)b=c=0;
    if(view==Rotate)c=d=0;
    if(view==Forward)a=b=c=0;
    return {{a,b,c,d}};
}
static Y camera(View view,int input){
    if(view==Unrelated)
        return {12.f*std::sin(input*1.17f),7.f*std::cos(.733f*input),.0f};
    auto p=controls(view,input).axis,old=controls(view,input-1).axis;
    auto transfer=[](float x) {
        float v=std::max(0.f,std::abs(x)-.105f);
        return std::copysign(.65f*v+.51f*v*v,x);
    };
    float yaw=22.f*(.72f*transfer(p[0])+.28f*transfer(old[0]))*(1.f-.26f*std::abs(p[3]));
    float slide=4.5f*transfer(p[2]),pitch=-16.f*transfer(p[1]);
    float radial=8.f*transfer(p[3])*(1.f-.15f*std::abs(p[0]));
    return {yaw+slide,pitch,radial};
}
static Y integrate(View v,int a,int b,int lag) {
    Y sum{};
    for(int t=a;t<b;++t){
        auto y=camera(v,t-lag);
        for(int k=0;k<3;k++)sum[k]+=y[k];
    }
    return sum;
}
static float error(const Y &measured,const Y &truth,float scale) {
    float q=0;
    for(int k=0;k<3;k++){
        float e=scale*measured[k]-truth[k];q+=e*e;
    }
    return q;
}
