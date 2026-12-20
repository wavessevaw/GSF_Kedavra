# SPDX-License-Identifier: GPL-3.0-or-later
"""Deterministic 800p orbit with a lit foreground, a thin strap and a crossing object.
Generate labeled input for low.py. No external images or game assets."""
import sys
from pathlib import Path
import numpy as np
from orbit import shape, make

out=Path(sys.argv[1])/'low'
out.mkdir(exist_ok=True)
y,x=np.ogrid[-400:400,-640:640]
x=x.astype('f');y=y.astype('f')
for case in ('cloak','cross'):
    random=np.random.default_rng(815)
    with (out/(case+'.raw')).open('wb') as f:
        for i,frame in enumerate(make('orbit',40,1.08)):
            # Flatten original foreground into the background. Static depth is unknown to the engine.
            lum=frame[:,:,1].astype('f')
            u=x-4*np.sin(i*.22)
            v=y-1.6*np.cos(i*.3)
            arm=(abs(u+.44*v-137)<19)&(v>-104)&(v<139)
            chest=(abs(u)<130-.0013*(v-30)**2)&(v>-49)
            hood=(u/65)**2+((v+116)/96)**2<1
            cloth=arm|chest|hood|((abs(u-.42*v+108)<5)&(v>-116))
            detail=83+13*np.sin(.22*u+.31*v)+21*np.cos(.14*u-.04*v)+6*np.sin(i*.47)
            detail+=37*(abs(u+.7*v+29)<13)
            noise=random.normal(0,2.1,shape[:2]).astype('f')
            z=x-40*(i-20)
            blocker=(z/147)**2+((y+80)/375)**2<1 if case=='cross' else False
            for k,c in enumerate((48,-8,-24)):
                fg=np.where(blocker,124+17*np.cos(z*.13)+c,detail+c)
                frame[:,:,k]=np.clip(noise+np.where(cloth|blocker,fg,lum+(-8,8,19)[k]),0,255)
            f.write(frame.tobytes())
