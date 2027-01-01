# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent moving silhouette crossing the forest. No masks enter the generator."""
from pathlib import Path
import cv2 as cv,numpy as np,sys,csv
from replay102 import frames,render
cv.setNumThreads(1)
root=Path.cwd()
k="rifle90-25"
v=root/'visual'
def make():
    rng=np.random.default_rng(413)
    alpha=np.zeros((800,1280),np.uint8)
    cv.fillPoly(alpha,[np.int32([(675,800),(545,600),(472,573),(475,535),(412,520),
     (412,485),(442,485),(448,470),(459,470),(459,485),(490,485),(500,462),(589,462),
     (607,485),(650,488),(661,523),(708,510),(731,522),(732,540),(855,603),(1000,800)])],255)
    pat=cv.resize(rng.uniform(0,1,(86,139)).astype('f'),(1280,800))
    ink=np.empty((800,1280,4),np.uint8)
    ink[:]=(26,32,49,255)
    ink[:,:,:3]+=(pat[:,:,None]*72).astype('uint8')
    for x in range(440,780,23):cv.line(ink,(x,497),(x+40,615),(130,122,107,255),3,cv.LINE_AA)
    with open(v/'rifle90.raw','wb') as rgb,open(v/'rifle90.alpha','wb') as mask:
        for i,bg in enumerate(frames(v/'rush90.raw')):
            dx=round(34*np.sin(.15*i));dy=round(11*np.cos(.21*i))
            m=np.roll(alpha,dx,axis=1)
            m=m[np.clip(np.arange(800)-dy,0,799)]
            obj=np.roll(ink,(dy,dx),(0,1))
            p=bg.copy()
            cv.copyTo(obj,m,p)
            p.tofile(rgb);m.tofile(mask)
def measure(model):
    render(root,model,k)
    ref,est=frames(v/'rifle90.raw'),frames(root/model/(k+'.raw'))
    mask=np.memmap(v/'rifle90.alpha',mode='r',dtype='uint8').reshape(-1,800,1280)
    rows=[]
    for line in open(root/model/(k+'.log')):
        if not line.startswith("T "):continue
        _,tick,idx,phase,lag,*_=line.split()
        i=int(tick); t=i-int(lag)
        if i<5:continue
        a,b=[cv.cvtColor(p,cv.COLOR_RGBA2GRAY) for p in (ref[t],est[i])]
        err=cv.absdiff(a,b)
        m=mask[t]
        inside=cv.erode(m,np.ones((13,13),np.uint8))
        edge=cv.dilate(m,np.ones((13,13),np.uint8))-inside
        out=cv.dilate(m,np.ones((101,101),np.uint8))-m
        rows.append([i,phase,*[cv.mean(err,mask=h)[0] for h in (inside,edge,out)],err.mean()])
        if i==11:cv.imwrite(str(root/model/'layer.jpg'),cv.cvtColor(np.vstack([ref[t,415:720,325:850],est[i,415:720,325:850]]),cv.COLOR_RGBA2BGR))
    with open(root/model/'layer.csv','w') as f:
        w=csv.writer(f);w.writerow(['slot','phase','interior','edge','outside','frame']);w.writerows(rows)
    for modes in ['BSP','BS','P']:
        rr=[r[2:] for r in rows if r[1] in modes]
        if rr:print(model,modes,len(rr),np.round(np.mean(rr,axis=0),4),flush=True)
if __name__=='__main__':
    make()
    for model in sys.argv[1:]:measure(model)
