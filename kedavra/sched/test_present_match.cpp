#include "kfg_present_match.hpp"
#include <cassert>
int main() {
    KfgPresentMatch<int,2> m;
    int a=0,b=0,c=0;
    m.put(&a,1,100); // before commit, callback before Present returns
    assert(m.take(&a,1)==100);
    assert(!m.take(&a,1)); // duplicate
    m.put(&a,2,200);
    m.put(&b,2,300);
    assert(!m.take(&c,2)); // unrelated context
    assert(m.take(&b,2)==300);
    assert(m.take(&a,2)==200); // out of order
    m.put(&a,3,400);
    m.take(&a,3); // failed ioctl cancellation
    assert(!m.take(&a,3));
    m.put(&a,4,500);
    m.put(&a,5,600); // context reused
    assert(!m.take(&a,4));
    assert(m.take(&a,5)==600);
    m.put(&a,6,700); m.put(&b,7,800); m.put(&c,8,900);
    assert(!m.take(&c,8));
    assert(m.take(&a,6)==700 && m.take(&b,7)==800);
}
