# SPDX-License-Identifier: GPL-3.0-or-later
"""Check turn.py captures plus cuts *after* a measured non-linear turn."""
from pathlib import Path
import csv, subprocess, sys
import numpy as np
root=Path(sys.argv[1]).resolve()
control,model=sys.argv[2:]
def load(name):
    with (root/('turn-'+name+'.csv')).open() as f:
        rows=list(csv.DictReader(f))
    out={(r['scene'],int(r['m']),int(r['key']),int(r['phase'])):r for r in rows}
    assert len(out)==len(rows)>0 and all(np.isfinite(float(v)) for row in rows for k,v in row.items() if k!='scene')
    return out
a,b=load(control),load(model)
assert a.keys()==b.keys()
def total(rows,keys,k):return sum(float(rows[j][k]) for j in keys)
for s in ('orbit','strafe','accelerate','whip','slow','reverse','track'):
    keys=[key for key in a if key[0]==s]
    assert len(keys)==11
    for k in ('ghost','missing','mae_g','flicker_g','grid32','repeats'):
        u,v=total(a,keys,k),total(b,keys,k)
        print(s,k,round(u/11,3),round(v/11,3))
        if k in ('ghost','mae_g','flicker_g','grid32') and s!='track':
            assert v<u, (s,k,u,v)
        if k=='repeats':assert v<=u
    if s in ('orbit','whip','reverse'):assert total(b,keys,'missing')==0
# For safety a turn may stop or cut immediately after the lens estimate.
raw=np.memmap(root/'turns/orbit.raw',dtype='uint8',mode='r').reshape(-1,800,1280,4)
for m in (2,3):
    old=raw[m]
    for label,next_frame in [('stop',old),('black',np.zeros_like(old)),('cut',np.roll(255-old,101,axis=1))]:
        frames=np.stack((raw[0],old,next_frame))
        frames[:,:,:,3]=255
        z=subprocess.run([root/'replay',root/model,'bridge',str(m)],input=frames.tobytes(),capture_output=True,check=True)
        imgs=np.frombuffer(z.stdout,dtype=np.uint8).reshape((-1,800,1280,4))
        assert len(imgs)==m-1
        for img in imgs:
            mixed=np.ones((800,1280),dtype=bool)
            for src in (old,next_frame):
                mixed&=(abs(img[:,:,:3].astype(np.int16)-src[:,:,:3]).max(2)>8)
            assert not mixed.any(),(label,m,mixed.sum())
        print('PASS',label,m)
