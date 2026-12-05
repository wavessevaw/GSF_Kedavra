#include "kfg_resource_policy.hpp"
#include <cassert>
int main() {
    assert(!KfgHudNeedsUpload(false,false,false));
    assert(KfgHudNeedsUpload(true,false,false));
    assert(KfgHudNeedsUpload(false,true,false));
    assert(KfgHudNeedsUpload(false,false,true));
    assert(!KfgPrefilterHistoryChanged(false,false,true,true)); // Focus on
    assert(!KfgPrefilterHistoryChanged(true,true,false,false)); // Focus off
    assert(!KfgPrefilterHistoryChanged(true,true,true,true));   // Focus level
    assert(KfgPrefilterHistoryChanged(true,false,true,false)); // prefilter changed
    assert(KfgPrefilterHistoryChanged(true,false,false,false));
    assert(KfgPrefilterHistoryChanged(false,false,true,false));
    assert(KfgPrefilterHistoryChanged(true,false,true,true));
    assert(KfgPrefilterHistoryChanged(true,true,true,false));
}
