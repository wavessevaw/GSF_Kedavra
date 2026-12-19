# SPDX-License-Identifier: GPL-3.0-or-later
"""Native 800p orbit tests. Omit real in-between times from the Vulkan inputs.
Run turn.py WORK_DIR MODEL [SCENE ...]. Uses no game assets or recorded controls.
"""
from pathlib import Path
import numpy as np, csv, subprocess, sys
root=Path(sys.argv[1]).resolve()
model=sys.argv[2]
folder=root/'turns'
folder.mkdir(exist_ok=True)
shape=(800,1280,4)
scenes=['orbit','strafe','track','accelerate','slow','whip','reverse']
def make(case):
    y,x=np.ogrid[-400:400,-640:640]
    x=x.astype(np.float32);y=y.astype(np.float32)
    # Pinhole pan over textured terrain, slatted fence and distant detail.
    for j in range(13):
        f=776.
        u=j-6
        angle={'slow':2.65,'whip':32.6,'orbit':13.5,'strafe':12,'track':-18,'accelerate':10,'reverse':8}[case]*u/f
        if case=='accelerate':angle+=.66*u*u/f
        if case=='reverse':angle=16*abs(u)/f
        t=np.tan(angle)
        d=1/(1-x*t/f)
        a=(x+f*t)*d
        b=y*d*np.hypot(1,t)
        if case=='track':a=a+5.25*u*(y>70)
        k=85+25*np.sin(.018*a+.007*b)+22*np.cos(.017*b-.006*a)+16*np.cos(.17*a-.06*b)+12*np.cos(.36*b+.23*a)
        k+=12*np.cos(.86*a+.46*b)*np.sin(.293*b)+10*np.sin(1.6*a-.74*b)
        k+=40*np.clip(2-np.abs((a+19)%39-19),0,1)*(b<80)
        k+=26*(np.cos(.107*b+.016*a)>.92)
        k+=16*np.sin(.006*a*b)*np.sin(.003*a)
        # Foreground silhouette has its own motion, shading and a narrow diagonal.
        sx={'strafe':4.4,'track':-6.,'slow':.55,'accelerate':1.4}.get(case,0.)
        px=x+112-u*sx
        py=y-22-(1.4*np.sin(.62*u) if sx else 0)
        mask=((px/51)**2+((py+142)/68)**2<1)|((np.abs(px)<(107-.00082*(py-87)**2))&(py>-88))
        mask|=(np.abs(px-.36*py-110)<21)&(py>-63)&(py<214)
        mask|=(np.abs(px+.68*py+55)<7)&(py>-246)&(py<95)
        rgb=np.empty(shape,np.uint8)
        shade=26*np.sin(.18*px+.03*py)+11*np.cos(.38*py)+15*np.sin(.05*px+.02*py)
        for i,col in enumerate((195,83,42)):
            rgb[:,:,i]=np.clip(np.where(mask,col+shade,k+(-21,9,25)[i]),0,255)
        rgb[:,:,3]=255
        yield rgb

def score(a,r,last,prev):
    # Signed residual. Temporal error includes the real->generated and
    # generated->real transitions. Luma residual jumps at 4-pixel borders.
    e=a[:,:,1].astype(np.int16)-r[:,:,1]
    dam=np.abs(e)
    bg=np.s_[32:-32,866:1246]
    def hero(s):return s[:,:,0].astype(np.int16)-s[:,:,2].astype(np.int16)>56
    m,n=hero(a),hero(r)
    dt=np.abs(e-last)
    dx=np.abs(e[:,4::4]-e[:,3:-1:4])
    dy=np.abs(e[4::4]-e[3:-1:4])
    return [int((m&~n).sum()),int((n&~m).sum()),dam.mean(),dt[bg].mean(),int((dx>32).sum()+(dy>32).sum()),int(np.array_equal(a,prev))]
cols='ghost missing mae_g flicker_g grid32 repeats'.split()
with (root/('turn-'+model+'.csv')).open('w') as f:
    out=csv.writer(f)
    out.writerow(['scene','m','key','phase',*cols])
    for case in sys.argv[3:] or scenes:
        path=folder/(case+'.raw')
        if not path.exists():
            with path.with_suffix('.tmp').open('wb') as stream:
                for img in make(case):stream.write(img.tobytes())
            path.with_suffix('.tmp').replace(path)
        raw=np.memmap(path,mode='r',dtype=np.uint8).reshape((13,*shape))
        for m in (2,3):
            stable=model=='stable'
            res=subprocess.run([root/'replay',root/model,'stable' if stable else 'bridge',str(m)],input=raw[::m].tobytes(),capture_output=True,check=True)
            outframes=np.frombuffer(res.stdout,dtype=np.uint8).reshape((-1,*shape))
            rows=[]
            for j in range(1,len(raw[::m])-1):
                prev=raw[m*j]
                last=0
                for l in range(1,m):
                    a=outframes[(j-1+int(stable))*(m-1)+l-1]
                    r=raw[m*j+l]
                    row=score(a,r,last,prev)
                    last=a[:,:,1].astype(np.int16)-r[:,:,1]
                    if l==m-1:row[3]+=np.mean(np.abs(last[32:-32,866:1246]))
                    prev=a
                    out.writerow([case,m,j,l,*row]);rows.append(row)
            print(model,case,m,' '.join(f'{k}={v:.2f}' for k,v in zip(cols,np.mean(rows,axis=0))),flush=True)
            f.flush()
