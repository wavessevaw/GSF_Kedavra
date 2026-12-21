# SPDX-License-Identifier: GPL-3.0-or-later
"""Full-resolution presentation trace. Evaluate transient luma errors against a
known 90 Hz sequence. Replay receives only the real frames at the specified ticks.
Example: python3 predictive/flicker.py DIR base orbit:45 cloak:22.5 freedoom1:30
DIR/base contains trace and the six modules. DIR/low contains raw 1280x800 RGBA8.
"""
import csv
from pathlib import Path
import subprocess
import sys
import numpy as np
from orbit import shape

def luma(x):
    return x[:,:,0].astype(np.float32)*.2126+x[:,:,1].astype(np.float32)*.7152+x[:,:,2].astype(np.float32)*.0722

def evaluate(root,name,case):
    scene,rate=case.split(':')
    src=np.memmap(root/'low'/(scene+'.raw'),dtype=np.uint8,mode='r').reshape((-1,*shape))
    if rate=='jitter':
        ticks=np.cumsum([0]+[2,3,4,3,2,2,4,5,4,2]*len(src))
        ticks=list(ticks[ticks<len(src)])
    else:
        n=int(2*float(rate))
        ticks=[(180*i+n-1)//n for i in range(len(src)) if (180*i+n-1)//n<len(src)]
    folder=root/name
    proc=subprocess.run([folder/'trace',folder,'45',*map(str,ticks)],input=src[ticks].tobytes(),
                        capture_output=True,check=True)
    stream=iter(np.frombuffer(proc.stdout,np.uint8).reshape((-1,*shape)))
    prev=src[0]
    history=[]
    records=[]
    (folder/(case+'.log')).write_bytes(proc.stderr)
    for line in proc.stderr.decode().splitlines():
        if not line.startswith("T "):continue
        _,tick,index,mode,delay,phase,*_=line.split()
        t,j=int(tick),int(index)
        frame=src[ticks[j]] if mode=='N' else src[ticks[j-1]] if mode=='C' else prev if mode=='R' else next(stream)
        truth=src[max(0,t-int(delay))]
        error=luma(frame)-luma(truth)
        if t>=ticks[2]-1:
            history.append((t,mode,delay,phase,error,int(np.array_equal(prev,frame))))
        if len(history)==3:
            at,m,lag,ph,e,rep=history[1]
            # Subtract the true change first. A native detail moving past a
            # screen pixel is not itself a reconstruction defect.
            flicker=np.abs(e-.5*(history[0][4]+error))
            records.append([scene,rate,at,m,lag,ph,rep,np.abs(e).mean(),(np.abs(e)>32).mean()*100,
                         np.abs(e-history[0][4]).mean(),flicker.mean(),(flicker>32).mean()*100,
                         np.abs(e[:,:32]).mean()+np.abs(e[:,-32:]).mean()])
            history.pop(0)
        prev=frame
    assert next(stream,None) is None
    assert records
    with (folder/(case+'.csv')).open('w',newline='') as f:
        out=csv.writer(f)
        out.writerow('scene fps tick mode delay phase repeat mae bad32 temporal impulse pulse32 border'.split())
        out.writerows(records)
    print(name,case,len(records),*np.round(np.mean([r[7:] for r in records],axis=0),4),flush=True)

if __name__=='__main__':
    for case in sys.argv[3:]:
        evaluate(Path(sys.argv[1]).resolve(),sys.argv[2],case)
