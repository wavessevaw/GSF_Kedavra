# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual completed RGBA16F metadata reader without a compositor."""
from pathlib import Path
import os
import subprocess as sp
import tempfile


def test_motion_decode():
    k = Path(__file__).resolve().parents[1]
    src = k / 'gamescope/src/kfg'
    code = (src / 'kfg.cpp').read_text()
    i = code.index('static KfgForecast::Pair Motion(')
    j = code.index('\n    }', i)
    test = r'''
#include "kfg_forecast.hpp"
#include <cassert>
#include <cstring>
#define KFG_STATS_WIDTH 262
struct Device {
    uint64_t completedSeqNo(){return 2;}
} g_device;
struct Row {
    uint16_t data[4*(KFG_STATS_WIDTH+1)+2]{};
    unsigned char *mappedData(){return reinterpret_cast<unsigned char *>(data);}
};
struct { unsigned directTested=0,directMatched=0,directMotion=0; } g_State;
struct Frame_t {
    unsigned directCount=2; bool directRead=false;
    unsigned ulPrevID=1;
    bool bAnalysisReady=true;
    unsigned analysisSeq=2;
    Row *pStats;
    unsigned statsOffset=4;
};
''' + code[i:j+6] + r'''
int main(){
    Row stats;
    auto s=stats.data+2;
    Frame_t end;
    end.pStats=&stats;
    KfgForecast f;
    f.span=f.delay=2;
    s[3]=0x3c00;
    s[KFG_STATS_WIDTH*4]=0x4000;s[KFG_STATS_WIDTH*4+1]=0x3c00;s[KFG_STATS_WIDTH*4+2]=0x3c00;
    auto still=Motion(&end,true,2);
    assert(still.ready());
    // The restart shortcut is part of the hybrid scheduler only. A 60 Hz
    // display always builds the real A/B field on the dedicated path.
    assert(f.currentPair(3,45,90,still) && f.currentPair(3,40,80,still));
    assert(!f.currentPair(3,30,60,still));
    s[12]=0xc900; // -10 expansion, no rotation
    s[14]=0x3c00;
    auto radial=Motion(&end,true,2);
    assert(radial.radial() && radial.zoom==-10.f && radial.spin==1.f);
    s[14]=0x7e00; // NaN must never enter a projection
    assert(!Motion(&end,true,2).radial());
    s[12]=s[14]=0;
    s[6]=0xcd00; // -20 px of translation, with no lens term
    auto pan=Motion(&end,true,2);
    assert(!pan.turn && pan.x==-20.f && !f.currentPair(3,45,90,pan) && !f.currentPair(3,40,80,pan));
    s[20]=0xca00;
    pan=Motion(&end,true,2);
    assert(pan.turn && pan.fast && pan.lx==-12.f);
    for(int idx=0;idx<4;++idx){
        auto &v=s[idx<2?6+idx:20+idx-2];
        auto saved=v;
        v=idx&1?0x7c00:0xfe00;
        auto corrupt=Motion(&end,true,2);
        assert(corrupt.cut && !corrupt.turn && !f.currentPair(3,45,90,corrupt) && !f.currentPair(3,40,80,corrupt));
        v=saved;
    }
    end.analysisSeq=3;
    end.directRead=false;
    assert(!Motion(&end,true,2).ready());
    assert(g_State.directTested==1 && g_State.directMatched==1 && g_State.directMotion==1);
}
'''
    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / 'decode'
        sp.run([os.environ.get('CXX', 'c++'), '-O3', '-ffast-math', '-std=c++17',
                '-I', str(src), '-I', str(k / 'sched'), '-x', 'c++', '-', '-o', str(exe)],
               input=test, text=True, check=True)
        sp.run([exe], check=True)


if __name__ == '__main__':
    test_motion_decode()
