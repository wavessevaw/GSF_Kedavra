# SPDX-License-Identifier: GPL-3.0-or-later
"""90 Hz display trace at a simulated source rate independent of the cap.
Run low.py DIR MODEL [scene ...] [--quick] [--cap45]. A model directory holds six SPVs and trace.
Use recordings/late[12].raw for held-out RGBA8 gameplay, sampled by index only.
"""
import csv, subprocess, sys
from pathlib import Path
import numpy as np
from orbit import make, shape

root=Path(sys.argv[1]).resolve()
model=sys.argv[2]
cap=45 if '--cap45' in sys.argv else 30
target_delay=1 if cap==45 else 2
dest=root/(('cap45-' if cap==45 else 'trace-')+model)
dest.mkdir(exist_ok=True)
inputs=root/'low'
inputs.mkdir(exist_ok=True)
cases=['orbit','strafe','track','accelerate','slow','whip','reverse','brake','shake','grain']
def clip(scene):
    if scene.startswith(('freedoom','cloak','cross')):return inputs/(scene+'.raw')
    if scene.startswith('late'):
        return root/'recordings'/(scene+'.raw')
    p=inputs/(scene+'.raw')
    if not p.exists():
        n=27
        case={'brake':'orbit','shake':'orbit','grain':'strafe'}.get(scene,scene)
        gen=make(case,n,.64 if case in ('accelerate','whip') else .81)
        if scene in ('brake','shake'):
            frames=list(gen)
            idx=list(range(13))+[12]*6+list(range(13,21)) if scene=='brake' else list(range(10))+list(range(9,1,-1))+list(range(2,11))
            gen=(frames[i] for i in idx)
        rng=np.random.default_rng(42)
        with p.with_suffix('.tmp').open('wb') as f:
            for a in gen:
                if scene=='grain':
                    a[:,:,:3]=np.clip(a[:,:,:3].astype(np.int16)+rng.integers(-6,7,(*shape[:2],1),dtype=np.int16),0,255)
                f.write(a.tobytes())
        p.with_suffix('.tmp').replace(p)
    return p

def mask(x):
    return x[:,:,0].astype(np.int16)-x[:,:,2]>56

def score(f,r,prev,pr,synthetic):
    err=f[:,:,:3].astype(np.int16)-r[:,:,:3]
    dg=err[:,:,1]
    ae=np.abs(err)
    dt=np.abs(dg-(prev[:,:,1].astype(np.int16)-pr[:,:,1]))
    dx=np.abs(dg[:,4::4]-dg[:,3:-1:4])
    dy=np.abs(dg[4::4]-dg[3:-1:4])
    ghost=lost=None
    if synthetic:
        m=mask(f);n=mask(r)
        ghost=int((m&~n).sum());lost=int((n&~m).sum())
    return (ae.mean(),100*(ae.max(2)>32).mean(),dt.mean(),int((dx>32).sum()+(dy>32).sum()),ghost,lost,int(np.array_equal(f,prev)),ae[:,:32].mean()+ae[:,-32:].mean())

def test(scene,rate):
    data=np.memmap(clip(scene),dtype=np.uint8,mode='r').reshape((-1,*shape))
    # A new frame is first visible on or after the sampled render instant.
    ticks=[(180*i+rate-1)//rate for i in range(100) if (180*i+rate-1)//rate<len(data)]
    path=dest/f'{scene}-{rate}'
    with path.with_suffix('.raw').open('wb') as target:
        res=subprocess.run([root/model/'trace',root/model,str(cap),*map(str,ticks)],input=data[ticks].tobytes(),stdout=target,stderr=subprocess.PIPE,check=True)
    log=res.stderr.decode()
    path.with_suffix('.txt').write_text(log)
    frames=iter(np.memmap(path.with_suffix('.raw'),dtype=np.uint8,mode='r').reshape((-1,*shape)))
    prev=pr=data[0]
    with path.with_suffix('.csv').open('w') as f:
        out=csv.writer(f)
        out.writerow('scene fps tick mode delay phase mae bad32 temporal grid ghost missing repeat border_sum'.split())
        for s in log.splitlines():
            if not s.startswith('T '):continue
            _,k,j,mode,delay,ph,*_=s.split()
            k=int(k);j=int(j)
            im=data[ticks[j]] if mode=='N' else data[ticks[j-1]] if mode=='C' else prev if mode=='R' else next(frames)
            # Fixed reference delay across variants; includes native/held slots.
            ref=data[max(0,k-(int(delay) if "--clock" in sys.argv else target_delay))]
            if k>=ticks[2]:
                out.writerow([scene,rate/2,k,mode,delay,ph,*score(im,ref,prev,pr,not scene.startswith(('late','freedoom')))])
            prev=im;pr=ref
        assert next(frames,None) is None
    if '--keep' not in sys.argv:path.with_suffix('.raw').unlink()
    print(scene,rate/2,flush=True)

for scene in ([a for a in sys.argv[3:] if not a.startswith('--')] or cases):
    for rate in ([45] if '--quick' in sys.argv else [40,45,50]):test(scene,rate)
