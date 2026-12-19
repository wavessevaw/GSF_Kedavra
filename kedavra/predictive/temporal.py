# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare errors over a sequence, including transitions to real frames.
Run temporal.py DATASET MODEL ... on a replay directory with input/*.raw.
Report the green channel of 8-bit SDR (not a perceptual quality metric).
"""
import numpy as np
from pathlib import Path
import subprocess as sp
import sys, csv
d=Path(sys.argv[1]).resolve()
for name in sys.argv[2:]:
    with (d/('temporal-'+name+'.csv')).open('w') as f:
        out=csv.writer(f)
        out.writerow('clip m key phase analysis_ms output_ms temporal_g border32 inner32 contrast target_contrast'.split())
        for path in sorted((d/'input').glob('*.raw')):
            raw=np.memmap(path,dtype=np.uint8,mode='r').reshape(-1,800,1280,4)
            for m in (2,3):
                z=sp.run([d/'replay',d/name,'bridge',str(m)],input=raw[::m].tobytes(),capture_output=True,check=True)
                ts=[l.split() for l in z.stderr.decode().splitlines() if l.startswith('COST ')]
                pixels=np.frombuffer(z.stdout,np.uint8).reshape(-1,800,1280,4)
                assert len(ts)==len(pixels)==(len(raw[::m])-2)*(m-1)
                for frame,(_,key,phase,a,b) in zip(pixels,ts):
                    i=int(key);j=int(phase)
                    target=raw[i*m+j,:,:,1].astype(np.int16)
                    sample=frame[:,:,1].astype(np.int16)
                    e=sample-target
                    dt=np.abs(e-(0 if j==1 else prev)).mean()
                    if j==m-1:dt+=np.abs(e).mean()
                    prev=e
                    def edges(v):
                        return np.abs(v[1:,:]-v[:-1,:]),np.abs(v[:,1:]-v[:,:-1])
                    def contrast(v):
                        dx,dy=edges(v)
                        return dx.mean()+dy.mean()
                    y,x=edges(e)
                    def jumps(offset):
                        return int((y[offset::4,:]>32).sum()+(x[:,offset::4]>32).sum())
                    out.writerow([path.stem,m,key,phase,a,b,dt,jumps(3),jumps(1),contrast(sample),contrast(target)])
                f.flush()
                print(name,path.stem,m,len(ts),flush=True)
