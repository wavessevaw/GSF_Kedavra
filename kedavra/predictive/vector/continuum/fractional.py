# SPDX-License-Identifier: GPL-3.0-or-later
"""Render producer poses at 1/F seconds, independent of the display grid.
Run from a folder with ./sweep and one subdirectory per pair_replay build.
Raw frames are temporary. Each shader run receives only the real poses.
"""
import numpy as np, cv2 as cv, sys, os, subprocess as sp, csv
from pathlib import Path
from pair_audit import audit
from replay102 import frames
cv.setNumThreads(1)
root=Path.cwd()
tmp=Path(os.environ.get("V",root))
rate=int(sys.argv[1])
hz=90
steps=70
dt=10**9//hz
speed=float(os.getenv('PAN_SPEED','240'))
ids=np.arange(steps*rate//hz+1)
times=ids*hz/rate
ticks=(ids*hz+rate-1)//rate
name=f"clock{hz}-{rate}"
nsfile=tmp/(name+'.ns')
nsfile.write_text(''.join(f"{round((s+1000-.24)*dt)}\n" for s in times))
def render(key,t):
    f=tmp/f"{key}.pose"
    np.savetxt(f,np.column_stack([np.deg2rad((t-steps*.5)*speed/hz),0*t]))
    out=tmp/f"{key}.raw"
    sp.run(['./sweep',str(speed),str(len(t)),str(hz),out,'/dev/null',f],check=True)
    return frames(out)
src=render('input',times)
ref=render('truth',np.arange(ticks[-1]+1)-3-np.mean((ticks-times)[:rate]))
# For this pure yaw camera, cylindrical projection turns angular speed
# into a constant horizontal translation. The projection is scoring only.
v,u=np.mgrid[-238:238:2,-520:520].astype('f')
xx=639.5+800*np.tan(u/800)
yy=399.5+v/np.cos(u/800)
def cyl(im):
    return cv.remap(cv.cvtColor(im,cv.COLOR_RGBA2GRAY),xx,yy,cv.INTER_LINEAR)
def step(a,b):
    # independent subpixel image registration. Positive yaw moves the image left.
    scores=cv.matchTemplate(b,a[:,100:-100],cv.TM_CCOEFF_NORMED)[0]
    m=int(scores.argmax())
    if not 0<m<len(scores)-1:raise RuntimeError('registration range')
    s,t,u=scores[m-1:m+2]
    dx=.5*(s-u)/min(-1.e-6,s-2*t+u)
    return 100-m-dx
def measure(tag,pics):
    old=cyl(pics[0])
    seq=[]
    for j in range(1,len(pics)):
        q=cyl(pics[j])
        motion=step(old,q)
        seq.append((j,float(motion),float(np.mean(cv.absdiff(cyl(ref[j]),q)))))
        old=q
    with open(f"{tag}-{name}.csv","w") as f:
        writer=csv.writer(f);writer.writerow(['slot','camera_px','y_mae_cyl']);writer.writerows(seq)
    v=np.array(seq)
    ideal=800*np.deg2rad(speed)/hz
    for start in [6,41]:
        s=v[v[:,0]>=start]
        print(tag,name,start,len(s),'rms pct',round(100*np.mean((s[:,1]/ideal-1)**2)**.5,4),'max pct',round(100*np.max(np.abs(s[:,1]/ideal-1)),4),'offset MAE',round(np.mean(s[:,2]),4),flush=True)
measure('truth',ref)
for tag in sys.argv[2:]:
    exe=root/tag
    run=sp.run([exe/'trace',exe,str(hz//2),*map(str,ticks)],input=src.tobytes(),capture_output=True,env={**os.environ,'KFG_REPLAY_HZ':str(hz),'KFG_REPLAY_SIGNAL_NS':str(nsfile)})
    log=exe/f"{name}.log"
    log.write_bytes(run.stderr)
    run.check_returncode()
    print(audit(log),'adjustments',run.stderr.count(b'ADJUST '))
    stream=iter(np.frombuffer(run.stdout,'u1').reshape(-1,800,1280,4))
    dst=tmp/tag
    dst.mkdir(exist_ok=True)
    with (dst/(name+'.raw')).open('wb') as f:
        prev=src[0]
        for l in run.stderr.decode().splitlines():
            if not l.startswith('T '):continue
            _,n,i,mode,*_=l.split()
            i=int(i)
            prev=prev if mode=='R' else src[i] if mode=='N' else src[i-1] if mode=='C' else next(stream)
            prev.tofile(f)
    assert next(stream,None) is None
    measure(tag,frames(dst/(name+'.raw')))
if not os.getenv('KEEP_SCENE'):
    for tag in sys.argv[2:]:(tmp/tag/(name+'.raw')).unlink()
