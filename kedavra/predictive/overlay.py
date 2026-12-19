"""Stationary, moving-background one- and two-pixel strokes, no UI from a game."""
from pathlib import Path
import numpy as np
import subprocess as sp,sys
# The final directory is the candidate. Optional preceding directories
# provide baselines and never disable checks for the candidate.
if len(sys.argv)<3:
    raise SystemExit('expected REPLAY_DIR [BASELINES ...] CANDIDATE_DIR')
d=Path(sys.argv[1]).resolve()
raw=np.frombuffer(sp.check_output([d/'replay','render','fast_pan']),np.uint8).reshape(-1,800,1280,4)
for m in [2,3]:
    frames=raw[[0,m,2*m]].copy()
    mask=np.zeros((800,1280),dtype=bool)
    for x,y in [(98,64),(930,690),(850,360),(640,400)]:
        mask[y-9:y+10,x]=1
        mask[y:y+2,x-6:x+7]=1
        mask[y+12:y+13,x-8:x+9]=1
    frames[:,mask,:3]=[255,0,255]
    for shader in sys.argv[2:]:
        data=sp.run([d/'replay',d/shader,'bridge',str(m)],input=frames.tobytes(),capture_output=True,check=True)
        out=np.frombuffer(data.stdout,np.uint8).reshape(-1,800,1280,4)
        assert len(out)==m-1
        for phase,image in enumerate(out,1):
            magenta=(image[:,:,0]>200)&(image[:,:,1]<60)&(image[:,:,2]>200)
            print(shader,m,phase,'damaged',int((mask&~magenta).sum()),'ghost',int((~mask&magenta).sum()),flush=True)

            if shader==sys.argv[-1]:
                assert not np.any(mask & ~magenta), (shader,m,phase)
                assert np.count_nonzero(~mask & magenta)<24,(shader,m,phase)
