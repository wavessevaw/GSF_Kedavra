# SPDX-License-Identifier: GPL-3.0-or-later
"""Use native 800p clips. Check *every* generated output around a static sight."""
from pathlib import Path
import numpy as np
import subprocess
import sys

root=Path(sys.argv[1]).resolve()
shape=(800,1280,4)
for step in (4,5):
    for scenario in ('orbit','strafe','brake'):
        frames=np.memmap(root/'low'/(scenario+'.raw'),dtype=np.uint8,mode='r').reshape((-1,*shape))
        ticks=list(range(0,len(frames),step))
        real=frames[ticks].copy()
        mask=np.zeros(shape[:2],dtype=bool)
        mask[399:402,639:642]=True
        marker=np.array([255,0,255])
        real[:,mask,:3]=marker
        for model in sys.argv[2:]:
            run=subprocess.run([root/model/'trace',root/model,'30',*map(str,ticks)],
                               input=real.tobytes(),capture_output=True,check=True)
            out=np.frombuffer(run.stdout,np.uint8).reshape((-1,*shape))
            bad=trail=0
            for image in out:
                bad+=int(np.sum(np.any(image[mask,:3]!=marker,axis=1)))
                ink=(image[:,:,0]>200)&(image[:,:,1]<60)&(image[:,:,2]>200)
                trail+=int((~mask&ink).sum())
            print(model,step,scenario,'rendered',len(out),'damaged',bad,'trail',trail,flush=True)
            if model==sys.argv[-1]:
                assert len(out) and bad==0 and trail==0
