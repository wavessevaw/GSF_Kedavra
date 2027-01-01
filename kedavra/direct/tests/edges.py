# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic SDR stress test for pair_replay. Pass paths to sweep and one or more shader+trace directories.
Reference masks and 90/60 Hz RGB stay in this evaluator. Only selected game frames go to replay.
"""
from pathlib import Path
import cv2 as cv, numpy as np, os, sys, subprocess as sp, csv
cv.setNumThreads(1)
sweep = Path(sys.argv[1]).resolve()
models = [Path(p).resolve() for p in sys.argv[2:]]
kernel = np.ones((3,3),np.uint8)
kernel[1,1]=0
def scene(rate,hz,n,kind):
    fd=os.memfd_create('scene')
    try:
        sp.run([sweep,str(rate),str(n),str(hz),'/proc/self/fd/'+str(fd),'/dev/null'],pass_fds=(fd,),check=True)
        with os.fdopen(os.dup(fd),'rb') as f:
            f.seek(0)
            rgb=np.fromfile(f,'u1').reshape(n,800,1280,4)
    finally:
        os.close(fd)
    masks=np.zeros(rgb.shape[:-1],'u1')
    if kind=='forest': return rgb,masks
    mask=masks[0].copy()
    # Same shape and pattern as the existing independent viewmodel benchmark.
    cv.fillPoly(mask,[np.int32([(675,800),(545,600),(472,573),(475,535),(412,520),
     (412,485),(442,485),(448,470),(459,470),(459,485),(490,485),(500,462),(589,462),
     (607,485),(650,488),(661,523),(708,510),(731,522),(732,540),(855,603),(1000,800)])],255)
    pat=cv.resize(np.random.default_rng(413).uniform(0,1,(86,139)).astype('f'),(1280,800))
    ink=np.empty((800,1280,4),'u1')
    ink[:]=(26,32,49,255)
    ink[:,:,:3]+=(pat[:,:,None]*72).astype('uint8')
    for x in range(440,780,23):cv.line(ink,(x,497),(x+40,615),(130,122,107,255),3,cv.LINE_AA)
    for i,bg in enumerate(rgb):
        dx,dy=(round(34*np.sin(.15*i)),round(11*np.cos(.21*i))) if kind=='rifle' else (0,0)
        masks[i]=np.roll(mask,dx,axis=1)[np.clip(np.arange(800)-dy,0,799)]
        cv.copyTo(np.roll(ink,(dy,dx),(0,1)),masks[i],bg)
        bg[399:402,639:642]=255
    return rgb,masks
def gray(buf):
    return cv.cvtColor(buf,cv.COLOR_RGBA2GRAY)
def isolated(g):
    return cv.max(cv.subtract(g,cv.dilate(g,kernel)),cv.subtract(cv.erode(g,kernel),g))
def measure(model,frames,masks,hz,ticks,kind,rate,fps):
    p=sp.run([model/'trace',model,'45',*map(str,ticks)],check=True,input=frames[ticks].tobytes(),
             capture_output=True,env=dict(os.environ,KFG_REPLAY_HZ=str(hz)))
    output=iter(np.frombuffer(p.stdout,'u1').reshape(-1,800,1280,4))
    rows=[]
    for line in p.stderr.splitlines():
        if not line.startswith(b'T '):continue
        _,tick,idx,mode,lag,*_=line.split()
        if mode not in [b'B',b'S']:continue
        t=int(tick)-int(lag)
        test=next(output)
        assert 0<=t<len(frames)
        ref=gray(frames[t]);g=gray(test);err=cv.absdiff(ref,g)
        m=masks[t]
        inside=cv.erode(m,np.ones((13,13),'u1'))
        edge=cv.dilate(m,np.ones((13,13),'u1'))-inside
        out=cv.dilate(m,np.ones((101,101),'u1'))-m
        wrong=(isolated(g)>35)&(isolated(ref)<10)&(err>35)
        missed=(isolated(ref)>35)&(isolated(g)<10)&(err>35)
        rows.append([t,wrong.sum(),missed.sum(),err.mean(),*[cv.mean(err,mask=a)[0] for a in (inside,edge,out)],(err>40).sum(),np.count_nonzero((err>40)&(out>0))])
        if len(rows) in (3,6,9) and os.getenv('SNAPS'):
            cv.imwrite(f'{kind}-{rate}-{fps}-{t}-{model.name}.png',cv.cvtColor(test[385:775,305:965],cv.COLOR_RGBA2BGR))
            cv.imwrite(f'{kind}-{rate}-{fps}-{t}-ref.png',cv.cvtColor(frames[t,385:775,305:965],cv.COLOR_RGBA2BGR))
    assert next(output,None) is None and rows
    return rows
w=csv.writer(sys.stdout)
w.writerow('name,rate,hz,fps,version,n,dots,missed,mae,interior,contour,outside,large,outside_large'.split(','))
cases=[('rifle',240,90,25),('fixed',240,90,25),('forest',240,90,25),('rifle',-200,90,30),('rifle',150,60,30),('forest',-195,90,27),('rifle',100,90,45)]
for kind,rate,hz,fps in cases[:int(os.environ.get('CASES',len(cases)))]:
    ticks=[round(i*hz/fps) for i in range(int(os.environ.get('PAIRS','6'))+1)]
    frames,masks=scene(rate,hz,ticks[-1]+1,kind)
    times=None
    for model in models:
        rows=measure(model,frames,masks,hz,ticks,kind,rate,fps)
        if times is not None:assert times==[r[0] for r in rows]
        times=[r[0] for r in rows]
        w.writerow([kind,rate,hz,fps,model.name,len(rows),*np.round(np.mean(rows,0)[1:],3)])
        sys.stdout.flush()
