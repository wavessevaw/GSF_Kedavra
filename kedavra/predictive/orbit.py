# SPDX-License-Identifier: GPL-3.0-or-later
import numpy as np
shape=(800,1280,4)
def make(case, count=13, rate=1., positions=None, probe=None):
    y,x=np.ogrid[-400:400,-640:640] if probe is None else (probe[0]-400,probe[1]-640)
    x=x.astype(np.float32);y=y.astype(np.float32)
    # Pinhole pan over textured terrain, slatted fence and distant detail.
    for j in range(count):
        f=776.
        u=(j-count//2)*rate if positions is None else positions[j]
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
        rgb=np.empty(shape if probe is None else (*x.shape,4),np.uint8)
        shade=26*np.sin(.18*px+.03*py)+11*np.cos(.38*py)+15*np.sin(.05*px+.02*py)
        for i,col in enumerate((195,83,42)):
            rgb[:,:,i]=np.clip(np.where(mask,col+shade,k+(-21,9,25)[i]),0,255)
        rgb[:,:,3]=255
        yield rgb
