// SPDX-License-Identifier: GPL-3.0-or-later
// Independent host-only ablation of KfgVector::observe + predict, no scheduler.
// Frames are perspective views of a textured cylinder, rendered at 90 Hz.
// The predictor only receives observations registered from past source images.
#include "kfg_vector.hpp"
#include <cassert>
#include <cstdio>
#include <vector>
#include <random>
#include <array>
namespace {
constexpr int W=1280,H=120, U=8192, V=256;
constexpr double F=800., tau=6.283185307179586;
using Image=std::vector<float>;
Image tex(U*V);
void makeTexture(){
    std::mt19937 prng(918313);
    for(int u=0;u<U;++u){
        int post=prng()%4;
        for(int v=0;v<V;++v){
            double pattern=43*std::sin(.021*u+.071*v)+36*std::cos(.054*u-.26*v);
            tex[v*U+u]=std::clamp(84+pattern+12*post+26*((u/17+v/9)%2)+prng()%22,0.,255.);
        }
    }
}
float sample(const Image &im,int stride,double x,double y){
    int i=int(x),j=int(y),base=j*stride+i;
    assert(x>=0 && y>=0 && i+1<stride && base+stride+1<int(im.size()));
    double a=x-i,b=y-j;
    return (1-b)*((1-a)*im[base]+a*im[base+1])+
           b*((1-a)*im[base+stride]+a*im[base+stride+1]);
}
Image render(double yaw){
    Image out(W*H);
    for(int x=0;x<W;++x){
        double r=(x-W/2)/F, u=(yaw+std::atan(r))*U/tau;
        u-=std::floor(u/U)*U;
        int i=int(u), k=(i+1)%U;
        double a=u-i,scale=U/(tau*F*std::sqrt(1+r*r));
        for(int y=0;y<H;++y){
            double v=V/2+(y-H/2)*scale;
            int j=int(v); double b=v-j;
            out[y*W+x]=(1-b)*((1-a)*tex[j*U+i]+a*tex[j*U+k])+
                       b*((1-a)*tex[(j+1)*U+i]+a*tex[(j+1)*U+k]);
        }
    }
    return out;
}
// Search the common equator of two input frames for an angular shift.
// No access to orientation metadata, cylinder texture or future pixels.
double measure(const Image &prev,const Image &now){
    constexpr int M=510;
    std::array<double,2*M+1> a{},b{};
    for(int x=-M;x<=M;++x){
        double px=W/2+F*std::tan(x/F);
        a[x+M]=sample(prev,W,px,H/2);
        b[x+M]=sample(now,W,px,H/2);
    }
    int best=0;
    double score=1e15, costs[683]{};
    for(int i=-341;i<=341;++i){
        double s=0;
        for(int x=-160;x<=160;x+=3){
            double d=b[x+M]-a[x+M+i];
            s+=d*d;
        }
        costs[i+341]=s;
        if(s<score){score=s;best=i;}
    }
    assert(std::abs(best)<341);
    double l=costs[340+best],r=costs[342+best];
    return (best+.5*(l-r)/std::max(1e-8,l+r-2*score))/F;
}
double mae(const Image &source,const Image &truth,double dyaw){
    // Identical interior in all arms. No border completion.
    double err=0;
    for(int x=350;x<W-350;++x){
        double r=(x-W/2)/F;
        double z=std::cos(dyaw)-r*std::sin(dyaw);
        double px=W/2+F*(r*std::cos(dyaw)+std::sin(dyaw))/z;
        for(int y=20;y<H-20;++y){
            double py=H/2+(y-H/2)/z;
            err+=std::abs(sample(source,W,px,py)-truth[y*W+x]);
        }
    }
    return err/((W-700)*(H-40));
}
struct Stats{
    int n=0,calls=0;
    double registration=0,center[4]{},luma[4]{};
    void print(const char* scene,int rate,int ticks){
        std::printf("%s,%d,%d,%d,%d,%.5f",scene,rate,ticks,n,calls,registration/n);
        for(double v:center)std::printf(",%.5f",v/n);
        for(double v:luma)std::printf(",%.5f",v/n);
        std::puts("");
    }
};
constexpr const char* names[]={"steady","smooth","release","snap"};
double speed(int scene,int t){
    switch(scene){
        case 0:return 270;
        case 1:return 300*std::sin(t*tau/83)+59*std::cos(t*tau/23);
        case 2:{int j=t%45;return (t/45%2?-1:1)*std::min(300.,30.*j)*std::exp(-.15*std::max(0,j-20));}
        default:return (t/31%2?-1:1)*(t%31<25?360:0);
    }
}
}
int main(){
    std::puts("scene,input_fps,horizon_ticks,samples,calls,registration_px,center_cv_px,center_acc_px,center_mlp_px,center_angular_px,luma_cv_mae,luma_acc_mae,luma_mlp_mae,luma_angular_mae");
    makeTexture();
    Stats total;
    for(int scene=0;scene<4;++scene){
        double yaw[183]{};
        for(int t=1;t<=182;++t)yaw[t]=yaw[t-1]+speed(scene,t)*tau/(360*90);
        for(int rate:{20,25,27,30,35,40,45}){
            KfgVector filter;
            Stats arm[2];
            int last=0;
            unsigned previousDt=0;
            double previousRate=0;
            Image prev=render(yaw[0]);
            for(int n=1;n<=rate*2;++n){
                int t=(90*n+rate-1)/rate;
                unsigned dt=t-last;
                auto src=render(yaw[t]);
                double turn=measure(prev,src);
                KfgVector::Pair p{};
                p.seq=p.completed=n;p.valid=p.mapped=p.turn=true;
                p.x=F*std::tan(turn);
                p.lx=p.x*float((W/2.)*(W/2.)/(F*F));
                filter.observe(p,dt);
                for(int h=1;h<=2;++h){
                    float amount=float(h)/dt;
                    unsigned before=filter.inferred;
                    double mlp=turn*filter.predict(amount);
                    double cv=turn*amount;
                    double acc=cv;
                    if(filter.w.dt && std::abs(filter.v.x)>2){
                        double dv=1-filter.w.x/filter.v.x;
                        acc*=std::clamp(1+.5*dv*(1+amount),.12,1.08);
                    }
                    // Unclipped acceleration from angular mean rates and
                    // the distance between their interval midpoints.
                    double angular=cv;
                    if(previousDt)angular+=h*(h+dt)*(turn/dt-previousRate)/(dt+previousDt);
                    // Future view and pose are accessed only after all forecasts.
                    auto truth=render(yaw[t+h]);
                    double poses[]={cv,acc,mlp,angular};
                    for(int i=0;i<4;i++){
                        double x=F*std::abs(std::tan(poses[i])-std::tan(yaw[t+h]-yaw[t]));
                        double y=mae(src,truth,poses[i]);
                        for(auto s:{&arm[h-1],&total}){s->center[i]+=x;s->luma[i]+=y;}
                    }
                    for(auto s:{&arm[h-1],&total}){
                        ++s->n;s->calls+=filter.inferred-before;
                        s->registration+=std::abs(p.x-F*std::tan(yaw[t]-yaw[last]));
                    }
                }
                previousRate=turn/dt;previousDt=dt;
                last=t;prev.swap(src);
            }
            for(int j=0;j<2;++j)arm[j].print(names[scene],rate,j+1);
        }
    }
    total.print("pooled",0,0);
    assert(total.calls>0);
}
