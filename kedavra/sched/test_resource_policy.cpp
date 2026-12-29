#include "kfg_resource_policy.hpp"
#include <cassert>
int main() {
    assert(!KfgHudNeedsUpload(false,false,false));
    assert(KfgHudNeedsUpload(true,false,false));
    assert(KfgHudNeedsUpload(false,true,false));
    assert(KfgHudNeedsUpload(false,false,true));
    // Eclipse has no spatial prefilter. A keepalive with an identical HUD
    // must not erase a pending upload before the command buffer records it.
    bool pending = KfgHudNeedsUpload(false,true,true);
    assert(pending);
    pending = KfgHudNeedsUpload(pending,false,true);
    assert(pending);
    pending = KfgHudNeedsUpload(pending,false,false);
    assert(pending);
    pending = false; // upload recorded
    assert(!KfgHudNeedsUpload(pending,false,false));
}
