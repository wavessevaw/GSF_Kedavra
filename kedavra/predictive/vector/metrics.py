# SPDX-License-Identifier: GPL-3.0-or-later
import sys,os,subprocess,csv
import cv2 as cv,numpy as np
from pathlib import Path
from replay102 import frames
cv.setNumThreads(1)
def y(a):return cv.cvtColor(a,cv.COLOR_RGBA2GRAY)
def track(a,b):
    # Compare corresponding output-to-output and truth-to-truth trajectories.
    p=np.mgrid[26:378:16,26:616:16].transpose(1,2,0).reshape(-1,2)[:,::-1].astype(np.float32).copy()
    f,g=[cv.resize(x,(640,400),interpolation=cv.INTER_AREA) for x in (a,b)]
    v,ok,err=cv.calcOpticalFlowPyrLK(f,g,p,None,winSize=(15,15),maxLevel=2)
    return 2*(v-p),(ok.ravel()>0)&(err.ravel()<16)
def classes(a):
    r,g,b=cv.split(a)[:3]
    leaves=cv.subtract(g,cv.max(r,b))>22
    wood=(cv.subtract(r,g)>10)&(77*r.astype('uint16')+150*g.astype('uint16')+29*b.astype('uint16')<115*256)
    return leaves,wood
def stats(model,key):
    scene=key.split('-')[0]
    tree=scene.startswith(('pan','rush','mix','snap','forward'))
    a=frames(model+'/'+key+'.raw')
    src=frames('visual/'+scene+'.raw')
    if tree:mask=np.memmap('visual/'+scene+'.alpha',dtype='uint8',mode='r').reshape(-1,800,1280)
    trace=[line.split() for line in open(model+'/'+key+'.log') if line.startswith('T ')]
    rows=[]
    for i,rec in enumerate(trace):
        if i<5: continue
        j=i-int(rec[4])
        im=y(a[i]); true=y(src[j])
        e=cv.subtract(im,true,dtype=cv.CV_32F)
        high=e-cv.GaussianBlur(e,(7,7),1.)
        roi=slice(0,800)
        eg=cv.absdiff(e[:,1:],e[:,:-1])
        block=eg[:,3::4].mean()-(eg[:,1::4].mean()+eg[:,2::4].mean()+eg[:,0::4].mean())/3.
        vals=dict(i=i,native=j,mode=rec[3],lag=int(rec[4]),ph=rec[5],mae=cv.mean(cv.absdiff(im,true))[0],large=100*np.mean(np.abs(e)>30),block=block)
        if i>5:
            vals['shimmer']=np.mean((high-priorHi)**2)
            v,ok=track(lastTrue,true)
            w,alive=track(last,im)
            mag=np.sum(v*v,axis=1)
            use=ok&(mag>=2.25)
            if np.sum(use)>60 and j==lastJ+1:
                speed=np.sum(w[use]*v[use],axis=1)/mag[use]
                vals['ratio']=float(np.median(speed))
                vals['jerk']=abs(1.-vals['ratio'])
                vals['p90']=np.percentile(np.abs(1.-speed),90)
                vals['lost']=100*(1.-np.mean(alive[use]))
        if tree:
            mm=mask[j]
            leaf=(mm==2)|(mm==4);wood=(mm==1)|(mm==3)
            foliage=leaf|wood
            le,tr=classes(a[i]);tle,ttr=classes(src[j])
            bg=(mm==0)&~(tle|ttr)
            vals.update(leaf=np.sum(leaf),missLeaf=np.sum(leaf&~le),wood=np.sum(wood),missWood=np.sum(wood&~tr),
                        sky=np.sum(foliage&(e>40)),bg=np.sum(bg),false=np.sum(bg&(le|tr)))
        if scene.startswith('rifle') and rec[3] in 'BSP':
            masks=np.memmap('visual/'+scene+'.alpha',dtype='uint8',mode='r').reshape(-1,800,1280)
            r=(masks[j]>=190).astype('uint8')
            band=cv.dilate(r,np.ones((11,11),'uint8'))!=cv.erode(r,np.ones((11,11),'uint8'))
            vals['contour']=np.mean(np.abs(e[band]))
        lastTrue,last,priorHi,lastJ=true,im,high,j
        rows.append(vals)
    with open(model+'/'+key+'.csv','w') as f:
        out=csv.DictWriter(f,fieldnames=list(dict.fromkeys(k for r in rows for k in r)))
        out.writeheader();out.writerows(rows)
    return rows
def summary(rows):
    avg=lambda k:np.mean([float(r[k]) for r in rows if r.get(k,'')!='']) if any(r.get(k,'')!='' for r in rows) else float('nan')
    add=lambda k:sum(int(r[k]) for r in rows if r.get(k,'')!='')
    return np.array([avg('mae'),avg('large'),np.sqrt(avg('shimmer')),avg('block'),100*avg('jerk'),avg('p90'),100*add('missLeaf')/max(1,add('leaf')),100*add('missWood')/max(1,add('wood')),100*add('sky')/max(1,add('leaf')+add('wood')),100*add('false')/max(1,add('bg')),avg('contour')])
