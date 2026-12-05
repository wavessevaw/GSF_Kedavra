#include "kfg_native_cadence.hpp"
#include <cassert>
int main() {
    KfgNativeCadence c;
    std::vector<double> ms;
    assert(c.observe(42,1,1000000000,false,ms));
    assert(!c.observe(42,1,1010000000,false,ms));
    assert(c.observe(42,2,1030000000,false,ms));
    assert(ms.size()==1 && ms[0]==30);
    assert(!c.observe(769,3,2000000000,true,ms));
    assert(ms.empty() && c.lastNs==0);
    assert(c.observe(42,2,9000000000,false,ms));
    assert(ms.empty());
    assert(c.observe(42,4,9030000000,false,ms));
    assert(ms.size()==1 && ms[0]==30);
    assert(c.observe(43,4,10000000000,false,ms));
    assert(ms.empty());
    assert(!c.observe(0,8,11000000000,false,ms));
    assert(ms.empty() && c.lastNs==0);
}
