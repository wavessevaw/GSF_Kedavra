# SPDX-License-Identifier: GPL-3.0-or-later
"""End-to-end check of the actual Vulkan command stream with synthetic dual stick telemetry."""
from pathlib import Path
import numpy as np
import os,subprocess
from replay102 import render
from metrics import stats,summary
ticks=220
axes=np.zeros((ticks,6),dtype='f')
v=np.arange(ticks)
axes[:,0]=.65*np.sin(v*.133)+.20*np.cos(v*.24)
axes[:,3]=.55*np.sin(v*.095)+.24*np.cos(v*.163)
axes[160:168]=0
axes[191:]*=-1
np.savetxt('axes.txt',axes)
# t sees the held input from t-1-4. Axes are never read ahead in replay.
poses=np.zeros((ticks,2))
for t in range(5,ticks):
    r,y=axes[t-5,[0,3]]
    poses[t]=poses[t-1]+[.044*r*(1+.24*abs(y)),.020*y]
np.savetxt('poses.txt',poses)
Path('visual').mkdir(exist_ok=True)
scene='sticks90'
subprocess.run(['./sweep','0',str(ticks),'90','visual/sticks90.raw','visual/sticks90.alpha','poses.txt'],check=True)
os.environ.update(KFG_REPLAY_SPARE='1',KFG_REPLAY_ORACLE='1',KFG_REPLAY_AXES='1')
for model in ['on','off']:
    if model=='on':os.environ['KFG_REPLAY_PAD']=str(Path.cwd()/'axes.txt')
    else:os.environ.pop('KFG_REPLAY_PAD',None)
    key=scene+'-30'
    render(Path.cwd(),model,key)
    a=stats(model,key)
    tr=[r.split() for r in Path(model,key+'.log').read_text().splitlines() if r.startswith('V ')]
    for name,l in [('all',a),('projections',[r for r in a if r['mode']=='P'])]:
        print(model,name,len(l),*np.round(summary(l)[:6],5),flush=True)
    print('assisted',sum(int(r[4]) for r in tr),'mlp',tr[-1][-1],flush=True)
    Path(model,key+'.raw').unlink()
