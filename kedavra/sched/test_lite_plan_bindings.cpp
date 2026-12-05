// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_plan_bindings.hpp"
#include <cassert>
struct Cmd {
    int *tex[12]{};
    bool near[12]{}, raw[12]{}, unnorm[12]{};
    unsigned writes=0, reads=0;
    void bindTexture(unsigned i,int *t){tex[i]=t;++writes;}
    void setTextureSrgb(unsigned i,bool b){raw[i]=b;++writes;}
    void setSamplerNearest(unsigned i,bool b){near[i]=b;++writes;}
    void setSamplerUnnormalized(unsigned i,bool b){unnorm[i]=b;++writes;}
    void dispatch(){for(auto t:tex) if(t) ++reads;}
};
int main(){
    Cmd c, ref;
    int a=1,b=2;
    KfgPlanBindings<int,12> cache;
    unsigned baseline=0;
    for(unsigned pass=0;pass<15;++pass){
        unsigned mask=pass%3==0?1:0;
        auto resolve=[&](unsigned i)->int*{return i==0?&a:i==1&&pass%4!=0?&b:nullptr;};
        cache.bind(&c,mask,resolve);
        for(unsigned i=0;i<12;++i){
            ref.bindTexture(i,resolve(i));
            ref.setTextureSrgb(i,true);
            ref.setSamplerNearest(i,(mask>>i)&1);
            ref.setSamplerUnnormalized(i,false);
            assert(c.tex[i]==ref.tex[i]&&c.raw[i]==ref.raw[i]&&c.near[i]==ref.near[i]&&c.unnorm[i]==ref.unnorm[i]);
        }
        c.dispatch();ref.dispatch();
    }
    assert(c.reads==ref.reads);
    assert(c.writes<ref.writes/4);
    // New plan starts with unknown external command-buffer bindings.
    c.tex[11]=&b;
    KfgPlanBindings<int,12> newPlan;
    newPlan.bind(&c,0,[&](unsigned)->int*{return nullptr;});
    for(auto t:c.tex)assert(!t);
}
