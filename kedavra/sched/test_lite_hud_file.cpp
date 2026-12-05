// SPDX-License-Identifier: GPL-3.0-or-later
#include "kfg_hud_file.hpp"
#include <cassert>
#include <cstdlib>
#include <unistd.h>
#include <fcntl.h>
int main() {
    char dir[]="/tmp/lite-hud-XXXXXX";
    assert(mkdtemp(dir));
    char path[128], temp[128];
    snprintf(path,sizeof(path),"%s/hud",dir);
    snprintf(temp,sizeof(temp),"%s/next",dir);
    FILE *w=fopen(path,"wb"); assert(w); fputs("first",w); fclose(w);
    KfgHudFile pinned{fopen(path,"rb"),&std::fclose};
    struct stat identity{}, st{};
    assert(pinned && !fstat(fileno(pinned.get()),&identity));
    assert(!utimensat(AT_FDCWD,path,nullptr,0) && !stat(path,&st));
    assert(KfgHudSameFile(identity,st));
    w=fopen(temp,"wb"); assert(w); fputs("other",w); fclose(w);
    assert(!rename(temp,path) && !stat(path,&st));
    assert(!KfgHudSameFile(identity,st));
    assert(!unlink(path)); pinned.reset(); assert(!rmdir(dir));
}
