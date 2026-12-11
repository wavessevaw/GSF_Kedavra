#include "kfg_post.h"
#include <cassert>

int main()
{
    for (int grade = 0; grade < 2; ++grade)
    for (int sharpen = 0; sharpen <= KFG_SHARPEN_DETAIL; ++sharpen)
    for (int aa = 0; aa <= KFG_AA_SMAA; ++aa)
    for (int finish = 0; finish < 2; ++finish) {
        kfg_post_cfg cfg{};
        cfg.grade = grade;
        cfg.sharpen = sharpen;
        cfg.aa = aa;
        cfg.finish = finish;
        kfg_plan plan;
        int output = kfg_plan_post(&plan, 1280, 800, &cfg, 0.5f);
        int stages = grade + (sharpen != 0) + (aa != 0) + finish;
        assert(kfg_post_uses_second_target(&plan) == (stages > 1));
        assert(output == (stages ? (stages - 1) % 2 : -1));
    }
}
