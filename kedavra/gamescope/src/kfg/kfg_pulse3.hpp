// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Pulse 3. Learn the response of the current view, never an action binding.
// Fixed-size per-session state. Targets are completed *real* image pairs only.
// The output scales an existing trajectory. It cannot issue new directions.
struct KfgPulse3 {
    static constexpr int axes=4, features=5*axes, outputs=3, lags=9;
    using X=std::array<float,features>;
    using Y=std::array<float,outputs>; // displacement per 90 Hz interval: x, y, expansion
    using L=std::array<X,features>;
    using Ns=uint64_t;
    static float dot(const Y &a,const Y &b) {
        return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
    }
    static Y difference(Y a,const Y &b) {
        for(int j=0;j<outputs;j++)a[j]-=b[j];
        return a;
    }
    // Causal held-axis basis. The integral of an interaction is not the
    // product of two averages when sticks move at different instants.
    static void integrate(X &x,const std::array<float,axes> &axis,float w) {
        float magnitude[2]={std::sqrt(axis[0]*axis[0]+axis[1]*axis[1]),
                            std::sqrt(axis[2]*axis[2]+axis[3]*axis[3])};
        for(int i=0;i<axes;++i){
            const float v=axis[i];
            x[i]+=w*v;
            x[4+i]+=w*v*std::abs(v);
            x[8+i]+=w*std::copysign(std::max(0.f,std::abs(v)-.18f),v);
            x[12+i]+=w*v*magnitude[1-i/2];
        }
    }
    static void acceleration(X &x,const X &past) {
        for(int j=0;j<axes;j++)x[16+j]=x[j]-past[j];
    }
    struct Regressor {
        L gram{};
        std::array<Y,features> rhs{},weight{};
        Y sum{};
        float mass=0, energy=0, errors=0, changes=0;
        X prior{};
        Y predict(const X &x) const {
            Y y{};
            for(int i=0;i<features;i++)
                for(int j=0;j<outputs;j++)y[j]+=x[i]*weight[i][j];
            return y;
        }
        // Positive ridge keeps even collinear controls well-conditioned.
        // Re-factor the small Gram matrix to avoid unbounded drift of
        // a recursively updated inverse after a long hold.
        void factor(L &l) const {
            for(int i=0;i<features;i++){
                for(int j=0;j<=i;j++){
                    float v=gram[i][j];
                    for(int k=0;k<j;k++)v-=l[i][k]*l[j][k];
                    l[i][j]=i==j ? 1.f/std::sqrt(std::max(.001f,v+.045f)) : v*l[j][j];
                }
            }
        }
        // Out-of-support changes, e.g. two previously identical sticks
        // suddenly separating, must not be resolved by arbitrary weights.
        float leverage(const X &x) const {
            L l;
            factor(l);
            X z{};
            float q=0;
            for(int i=0;i<features;i++){
                float v=x[i];
                for(int j=0;j<i;j++)v-=l[i][j]*z[j];
                z[i]=v*l[i][i];
                q+=z[i]*z[i];
            }
            return q;
        }
        void update(const X &x,const Y &y,float keep){
            // Score the prediction with the previous weights before revealing y.
            const auto delta=difference(predict(x),y);
            float change=0;
            for(int i=0;i<axes;++i)change+=std::abs(x[i]-prior[i]);
            changes=keep*changes+float(mass>0 && change>.10f);
            prior=x;
            mass=keep*mass+1.f;
            errors=keep*errors+dot(delta,delta);
            energy=keep*energy+dot(y,y);
            for(int j=0;j<outputs;j++)sum[j]=keep*sum[j]+y[j];
            for(int i=0;i<features;i++){
                for(int j=0;j<=i;j++)gram[i][j]=keep*gram[i][j]+x[i]*x[j];
                for(int j=0;j<outputs;j++)rhs[i][j]=keep*rhs[i][j]+x[i]*y[j];
            }
            L l;
            factor(l);
            for(int i=0;i<features;++i){
                Y w=rhs[i];
                for(int j=0;j<i;j++)for(int k=0;k<outputs;k++)w[k]-=l[i][j]*weight[j][k];
                for(int k=0;k<outputs;k++)weight[i][k]=w[k]*l[i][i];
            }
            for(int i=features-1;i>=0;i--){
                for(int j=i+1;j<features;j++)
                    for(int k=0;k<outputs;k++)weight[i][k]-=l[j][i]*weight[j][k];
                for(float &v:weight[i])v*=l[i][i];
            }
        }
        float score() const {
            if(mass<16 || changes<6)return 0;
            float variance=energy-dot(sum,sum)/mass;
            if(variance<mass*.6f)return 0;
            return 1.f-errors/variance;
        }
    };
    Regressor model[lags]{};
    int best=-1;
    float confidence=0;
    Ns start=0, end=0;
    Y measured{};

    // Separate validation from training so an outlier cannot qualify itself.
    void consider(int lag,const X &x,const Y &y,float keep,bool permit){
        Regressor &reg=model[lag];
        float score=reg.score();
        if(permit && score>.81f && score>confidence){
            Y d=difference(reg.predict(x),y);
            if(dot(d,d)<.075f*dot(y,y)){
                best=lag;
                confidence=score;
                measured=y;
            }
        }
        reg.update(x,y,keep);
    }
    float scale(const X &next) const {
        if(best<0)return 1.f;
        const Regressor &r=model[best];
        const float strength=dot(measured,measured);
        const Y delta=difference(r.predict(next),r.predict(r.prior));
        const float change=dot(delta,measured)/strength;
        // A scalar phase is meaningful only along the current trajectory.
        // Lateral intent can brake a confirmed projection but cannot steer it.
        if(std::abs(change)<.055f || change*change*strength<.40f*r.errors/r.mass ||
           (change>0 && dot(delta,delta)>2.f*change*change*strength))return 1.f;
        const float q=r.leverage(next);
        if(q>=2.0f)return 1.f;
        const float trust=std::clamp((confidence-.81f)/.14f,0.f,1.f)*
                          std::clamp((2.f-q)/1.50f,0.f,1.f);
        return 1.f+trust*std::clamp(change,-.80f,.10f);
    }
};
