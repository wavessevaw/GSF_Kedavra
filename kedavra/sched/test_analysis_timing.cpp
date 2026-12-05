#include "kfg_analysis_timing.hpp"
#include <cassert>
int main() {
    KfgAnalysisTiming t;
    assert(!t.sample(1,true,true,false,120)); // first luma only
    assert(!t.sample(2,true,false,true,1000));
    assert(t.sample(2,false,true,true,2000)==3000);
    assert(!t.sample(2,false,true,true,2000)); // duplicate
    assert(!t.sample(3,true,false,true,3000)); // interrupted
    assert(!t.sample(4,false,true,true,2000)); // missing first
    assert(t.sample(5,true,true,true,1500)==1500); // whole pair
    assert(!t.sample(6,true,false,true,500));
    assert(!t.sample(7,true,false,true,600));
    assert(t.sample(7,false,true,true,700)==1300);
    assert(!t.sample(8,false,true,true,200));
}
