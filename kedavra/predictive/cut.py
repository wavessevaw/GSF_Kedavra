"""Feed A,B with real motion, then C of unrelated content; check for mixed output."""
from pathlib import Path
import numpy as np
import subprocess as sp, sys
# The final directory is the candidate. Optional preceding directories
# provide baselines and never disable checks for the candidate.
if len(sys.argv)<3:
    raise SystemExit('expected REPLAY_DIR [BASELINES ...] CANDIDATE_DIR')
d=Path(sys.argv[1]).resolve()
def inputs(name):
    return np.frombuffer(sp.check_output([d/'replay','render',name]),np.uint8).reshape(-1,800,1280,4)
pan=inputs('fast_pan')
fresh=inputs('scene_cut')
for shader in sys.argv[2:]:
    for m in [2,3]:
        # A, B show a translation, C is a different shot.
        old=pan[m]
        for kind,new in [('cut',fresh[-1]),('black',np.zeros_like(old)),('stop',old),('move',pan[m*2])]:
            seq=np.stack((pan[0],old,new))
            out=sp.run([d/'replay',d/shader,'bridge',str(m)],input=seq.tobytes(),capture_output=True,check=True)
            out=np.frombuffer(out.stdout,np.uint8).reshape(-1,800,1280,4)
            assert len(out)==m-1
            mixed=[]
            for image in out:
                def diff(a):return np.max(np.abs(image[:,:,:3].astype(np.int16)-a[:,:,:3]),axis=2)
                mixed.append(float(round(100*np.mean(np.minimum(diff(old),diff(new))>8),4)))
            print(shader,kind,m,mixed,flush=True)
            if shader==sys.argv[-1]:
                if kind in ('cut','stop','black'):assert not any(mixed)
                if kind=='move':assert min(mixed)>50
