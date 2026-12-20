# SPDX-License-Identifier: GPL-3.0-or-later
"""Native 800p orbit tests. Omit real in-between times from the Vulkan inputs.
Run turn.py WORK_DIR MODEL [SCENE ...]. Uses no game assets or recorded controls.
"""
from pathlib import Path
from orbit import make, shape
import numpy as np, csv, subprocess, sys
root=Path(sys.argv[1]).resolve()
model=sys.argv[2]
folder=root/'turns'
folder.mkdir(exist_ok=True)
scenes=['orbit','strafe','track','accelerate','slow','whip','reverse']

def score(a,r,last,prev):
    # Signed residual. Temporal error includes the real->generated and
    # generated->real transitions. Luma residual jumps at 4-pixel borders.
    e=a[:,:,1].astype(np.int16)-r[:,:,1]
    dam=np.abs(e)
    bg=np.s_[32:-32,866:1246]
    def hero(s):return s[:,:,0].astype(np.int16)-s[:,:,2].astype(np.int16)>56
    m,n=hero(a),hero(r)
    dt=np.abs(e-last)
    dx=np.abs(e[:,4::4]-e[:,3:-1:4])
    dy=np.abs(e[4::4]-e[3:-1:4])
    return [int((m&~n).sum()),int((n&~m).sum()),dam.mean(),dt[bg].mean(),int((dx>32).sum()+(dy>32).sum()),int(np.array_equal(a,prev))]
cols='ghost missing mae_g flicker_g grid32 repeats'.split()
with (root/('turn-'+model+'.csv')).open('w') as f:
    out=csv.writer(f)
    out.writerow(['scene','m','key','phase',*cols])
    for case in sys.argv[3:] or scenes:
        path=folder/(case+'.raw')
        if not path.exists():
            with path.with_suffix('.tmp').open('wb') as stream:
                for img in make(case):stream.write(img.tobytes())
            path.with_suffix('.tmp').replace(path)
        raw=np.memmap(path,mode='r',dtype=np.uint8).reshape((13,*shape))
        for m in (2,3):
            stable=model=='stable'
            res=subprocess.run([root/'replay',root/model,'stable' if stable else 'bridge',str(m)],input=raw[::m].tobytes(),capture_output=True,check=True)
            outframes=np.frombuffer(res.stdout,dtype=np.uint8).reshape((-1,*shape))
            rows=[]
            for j in range(1,len(raw[::m])-1):
                prev=raw[m*j]
                last=0
                for l in range(1,m):
                    a=outframes[(j-1+int(stable))*(m-1)+l-1]
                    r=raw[m*j+l]
                    row=score(a,r,last,prev)
                    last=a[:,:,1].astype(np.int16)-r[:,:,1]
                    if l==m-1:row[3]+=np.mean(np.abs(last[32:-32,866:1246]))
                    prev=a
                    out.writerow([case,m,j,l,*row]);rows.append(row)
            print(model,case,m,' '.join(f'{k}={v:.2f}' for k,v in zip(cols,np.mean(rows,axis=0))),flush=True)
            f.flush()
