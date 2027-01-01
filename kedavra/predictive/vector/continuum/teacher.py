# SPDX-License-Identifier: GPL-3.0-or-later
"""Read independent pose labels and the two disputed shader landings.
Usage in a private replay directory with a teacher binary and a labelled sweep."""
import sys
import numpy as np
from pathlib import Path
from replay102 import frames,render

def collect(case):
    scene=case.split('-')[0]
    render(Path.cwd(),'teacher',case)
    root=Path('teacher')/case
    lab=frames(str(root)+'.raw')
    ref=frames('visual/'+scene+'.raw')
    mask=np.memmap('visual/'+scene+'.alpha',dtype='uint8',mode='r').reshape(-1,800,1280)
    rng=np.random.default_rng(719)
    samples=[]
    for line in Path(str(root)+'.log').read_text().splitlines():
        if line.startswith('T '):
            _,n,src,mode,d,t,*rest=line.split()
            if mode not in ('S','B'): continue
            j=int(n)-int(d)
            im=lab[int(n)]
            valid=np.flatnonzero(im[:,:,3].ravel()>0)
            if not len(valid):continue
            sel=rng.choice(valid,min(12000,len(valid)),replace=False)
            arr=im.reshape(-1,4)[sel].astype('f')
            arr[:,3]-=1
            g=ref[j].reshape(-1,4)[sel,:3].astype('f')@np.float32([.299,.587,.114])
            layer=mask[j].ravel()[sel]
            samples.append(np.column_stack((arr/255.,np.full(len(sel),float(t),'f'),g/255.,layer)))
    out=np.concatenate(samples)
    print(case,out.shape,'mean abs endpoint difference',np.abs(out[:,0]-out[:,1]).mean())
    np.save(str(root)+'.npy',out)
for arg in sys.argv[1:]:
    collect(arg)
