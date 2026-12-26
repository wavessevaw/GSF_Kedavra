# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure camera position from rendered pixels, independently of estimated flow.
Run after low.py has prepared orbit/slow/whip.raw. Sampling applies only to
measurement. All inputs to Vulkan and all emitted frames are full 1280x800.
"""
from pathlib import Path
import csv, subprocess, sys
import numpy as np
from orbit import shape, make

def poses(root, scene, count):
    # Four quadrants, away from moving foreground. Repeatable locations
    # reduce the risk of synchronising samples to the simulated fence.
    rng=np.random.default_rng(1801)
    x=rng.integers(76,340,(4,768))
    x[2:]=1279-x[2:]
    y=rng.integers(48,400,(4,768))
    y[1::2]=799-y[1::2]
    grid=np.arange((count-1)*64+1)/64.
    u=(grid-count//2)*(.64 if scene=='whip' else .81)
    index=np.array([v[:,:,1] for v in make(scene,len(grid),positions=u,probe=(y,x))],np.int16)
    return y,x,grid,index

def run(root, model, scene, rate, frames, bank):
    y,x,grid,index=bank
    if rate=='jitter':
        ticks=[0,2,5,9,12,14,16,20,25]
    elif rate=='late':
        # Follow a two-slot carry with a five-slot gap, then recover.
        ticks=[0,2,5,9,12,14,16,21,24,26]
    else:
        ticks=list(range(0,len(frames),int(90/float(rate))))
    d=root/model
    result=subprocess.run([d/'trace',d,'45',*map(str,ticks)],input=frames[ticks].tobytes(),
                          capture_output=True,check=True)
    stream=iter(np.frombuffer(result.stdout,np.uint8).reshape((-1,*shape)))
    prev=frames[0]
    rows=[]
    for line in result.stderr.decode().splitlines():
        if not line.startswith('T '):continue
        _,tick,j,m,lag,*_=line.split()
        t,k=int(tick),int(j)
        image=frames[ticks[k]] if m=='N' else frames[ticks[k-1]] if m=='C' else prev if m=='R' else next(stream)
        prev=image
        if t<ticks[2]:continue
        lo=max(0,(t-5)*64)
        hi=(t+2)*64
        err=np.abs(index[lo:hi]-image[y,x,1]).mean(axis=2)
        q=grid[lo+err.argmin(axis=0)]
        if m=='N':assert np.all(q==ticks[k]),(q,ticks[k])
        rows.append([t,m,lag,*q,float(np.median(q)),float(np.ptp(q))])
    assert next(stream,None) is None
    with (d/f'pose-{scene}-{rate}.csv').open('w',newline='') as f:
        out=csv.writer(f)
        out.writerow('tick mode delay tl bl tr br position spread'.split())
        out.writerows(rows)
    step=np.diff([r[-2] for r in rows])
    if rate=='late':
        # Four independently tracked quadrants. No two-step catch-up
        # on this constant-speed pan, including when a real returns.
        assert np.all((step>0) & (step<1.5)),step
    print(model,scene,rate,len(step),'stalls',sum(step<=0),'backsteps',sum(step<0),
        'RMS',round(float(np.sqrt(((step-1)**2).mean())),5),
        'spread',round(float(np.mean([r[-1] for r in rows])),5),flush=True)

if __name__=='__main__':
    root=Path(sys.argv[1]).resolve()
    for scene in ('orbit','slow','whip'):
        frames=np.memmap(root/'low'/(scene+'.raw'),dtype=np.uint8,mode='r').reshape((-1,*shape))
        bank=poses(root,scene,len(frames))
        for model in sys.argv[2:]:
            for rate in (['45','30','22.5','jitter','late'] if scene=='orbit' else ['45']):
                run(root,model,scene,rate,frames,bank)
