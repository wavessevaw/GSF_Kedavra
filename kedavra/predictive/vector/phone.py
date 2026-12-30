# SPDX-License-Identifier: GPL-3.0-or-later
"""Optional stress test only. Requires the user's local copy of IMG_4067.mov.
Not a native feed. No training, no distribution of images or source video."""
import os,sys,cv2 as cv,numpy as np
from pathlib import Path
from replay102 import render
from metrics import stats,summary
cv.setNumThreads(1)
root=Path.cwd()
scene='phone90'
src=root/'visual'/(scene+'.raw')
src.parent.mkdir(exist_ok=True)
v=cv.VideoCapture(sys.argv[1])
v.set(cv.CAP_PROP_ORIENTATION_AUTO,0)
assert v.isOpened()
print('container',v.get(cv.CAP_PROP_FPS),v.get(cv.CAP_PROP_FRAME_COUNT))
# Approximate 120 Hz acquisition from the stated filming mode. Treat
# decoded frames as a numbered sequence. Never infer the actual panel pace.
idx={int(round(t*120/90))+8 for t in range(90)}
with src.open('wb') as out:
    for t in range(max(idx)+1):
        ok,im=v.read()
        if not ok: raise ValueError(f'frame {t}')
        if t in idx:
            im=cv.flip(im,-1)
            assert im.shape[:2]==(1080,1920)
            im=cv.resize(im[:,96:1824],(1280,800),interpolation=cv.INTER_AREA)
            cv.cvtColor(im,cv.COLOR_BGR2RGBA).tofile(out)
v.release()
for rate in (25,30):
    key=scene+'-'+str(rate)
    for model in ('base','final'):
        render(root,model,key)
        a=stats(model,key)
        print(model,key,'all',*np.round(summary(a)[:6],4),flush=True)
        for tag in ('P','BS'):
            b=[r for r in a if r['mode'] in tag]
            if b:print(model,key,tag,len(b),*np.round(summary(b)[:6],4),flush=True)
        (root/model/(key+'.raw')).unlink()
src.unlink()
