# SPDX-License-Identifier: GPL-3.0-or-later
"""Controlled camera stress using just one texture from the user's IMG_4073.
No claim that the phone recorded clean source frames or GPU timings.
The contact mask, exact poses and reference images are scoring data only."""
import cv2 as cv, sys, numpy as np
from pathlib import Path
from replay102 import frames
cv.setNumThreads(1)
def render(still,out):
    im=cv.imread(still)
    assert im.shape==(1080,1920,3)
    h=cv.getPerspectiveTransform(2*np.float32([[132,25],[842,49],[853,509],[79,474]]),
            np.float32([[0,0],[1279,0],[1279,799],[0,799]]))
    fg=cv.warpPerspective(im,h,(1280,800))
    mask=np.zeros(fg.shape[:2],np.uint8)
    poly=np.float32([[460,505],[469,451],[480,445],[499,444],[495,425],[518,411],
        [517,398],[512,356],[522,340],[530,344],[545,368],[558,383],
        [561,429],[580,437],[605,499]])*2
    pts=cv.perspectiveTransform(poly[None],h)[0]
    cv.fillPoly(mask,[np.int32(pts)],255)
    bg=fg.copy()
    # Hide the phone overlay and remove the stationary foreground from the
    # texture used for rotation. This is a lab fixture, not runtime input.
    bg[:112,1175:]=bg[:112,1070:1175]
    bg[515:,630:910]=bg[515:,920:1200]
    f=700.
    y,x=np.mgrid[:800,:1280].astype('f')
    x-=639.5;y-=399.5
    with open(out,'wb') as fp:
        for i in range(49):
            a=.44*np.sin((i-6)*np.pi/24)
            t=np.tan(a)
            u=639.5+(x+f*t)/(1-x*t/f)
            v=399.5+y/(np.cos(a)*(1-x*t/f))
            frame=cv.remap(bg,u.astype('f'),v.astype('f'),cv.INTER_LINEAR,borderMode=cv.BORDER_REFLECT_101)
            cv.copyTo(fg,mask,frame)
            cv.cvtColor(frame,cv.COLOR_BGR2RGBA).tofile(fp)
def score(model,key):
    import csv
    scene=key.split('-')[0]
    src=frames('visual/'+scene+'.raw')
    out=frames(model+'/'+key+'.raw')
    # The opaque near layer is fixed throughout the rendered sequence.
    # Identify its unchanging samples independently of the outputs.
    fixed=(src[0,540:,630:910,:3]==src[9,540:,630:910,:3]).all(axis=-1)
    for i in [3,16,24,36,45]:
        fixed &= (src[0,540:,630:910,:3]==src[i,540:,630:910,:3]).all(axis=-1)
    near=[]
    rows=[]
    for l in open(model+'/'+key+'.log'):
        if not l.startswith('T '):continue
        _,tick,idx,mode,lag,*_=l.split()
        i=int(tick); t=i-int(lag)
        if i<5:continue
        a,b=[cv.cvtColor(v,cv.COLOR_RGBA2GRAY) for v in (src[t],out[i])]
        if mode in 'BSP':
            near.append(cv.absdiff(a,b)[540:,630:910][fixed].mean())
        lo,hi=(141,186)
        def compare(a,b):
            tree=a<lo; sky=a>hi
            return [tree.sum(), (tree&(b>hi)).sum(), sky.sum(),(sky&(b<lo)).sum()]
        band=np.s_[90:430,120:1160]
        core=np.s_[90:430,250:1030]
        edge=np.s_[90:430,0:120]
        rows.append([i,t,mode,*compare(a[band],b[band]),*compare(a[core],b[core]),*compare(a[edge],b[edge])])
        if i in (8,11,15,28,31,34,41):
            cv.imwrite(model+'/'+key+'-'+str(i)+'.jpg',cv.cvtColor(np.vstack([src[t][90:430],out[i][90:430]]),cv.COLOR_RGBA2BGR),[1,96])
    with open(model+'/'+key+'.tree','w') as f:
        w=csv.writer(f);w.writerow(['tick','reference','mode']+[s+k for s in ('','core_','left_') for k in ('dark','missing','bright','false')]);w.writerows(rows)
    print(model,key,'static foreground luma MAE',np.mean(near),flush=True)
    for modes in ('BSP','BS','P','NCR'):
        r=[v[3:] for v in rows if v[2] in modes]
        if len(r):
            n=np.sum(r,axis=0)
            print(model,key,modes,len(r),'missing/added %',np.round(100*n[1::2]/np.maximum(1,n[::2]),3),flush=True)
if __name__=='__main__':
    if sys.argv[1]=='render':render(*sys.argv[2:])
    else:score(*sys.argv[1:])
