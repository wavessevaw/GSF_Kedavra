#!/usr/bin/env python3
"""Analytic point-sampling control for PG.1, with exact motion.
Catmull-Rom spatial surrogate, NOT the production SR.8 cascade or hardware timing."""
import numpy as np

def smooth(a,b,x):
    t=np.clip((x-a)/(b-a),0,1)
    return t*t*(3-2*t)

def sample(im,x,y,cubic=False):
    ix=np.floor(x).astype(int); iy=np.floor(y).astype(int)
    f=x-ix; g=y-iy
    def weights(t):
        return [-.5*t+t*t-.5*t**3,1-2.5*t*t+1.5*t**3,
                .5*t+2*t*t-1.5*t**3,-.5*t*t+.5*t**3] if cubic else [1-t,t]
    wx,wy=weights(f),weights(g)
    offset=-1 if cubic else 0
    out=np.zeros_like(x,dtype=float)
    for j in range(len(wy)):
        for i in range(len(wx)):
            out+=wx[i]*wy[j]*im[np.clip(iy+j+offset,0,im.shape[0]-1),
                                  np.clip(ix+i+offset,0,im.shape[1]-1)]
    return out

def run(fn,dx,dy,wrong=False,cut=False,hud=False):
    h,w=128,192
    Y,X=np.mgrid[:h,:w]; y,x=np.mgrid[:h*5//4,:w*5//4]*.8-.1
    curr=fn(X,Y);prev=fn(X+dx,Y+dy) if not cut else 1-fn(X,Y)
    if hud:
        curr[20:35,30:70]=prev[20:35,30:70]=.9
    base=np.clip(sample(curr,x,y,True),0,1);truth=fn(x,y)
    bdx,bdy=-dx,-dy
    if wrong: bdx+=1.0
    px=np.floor(x+bdx+.5);py=np.floor(y+bdy+.5)
    rx=px+dx;ry=py+dy
    phase=np.maximum(abs(rx-np.round(rx)),abs(ry-np.round(ry)))
    actual=sample(prev,px,py);pred=np.clip(sample(base,(rx+.1)/.8,(ry+.1)/.8,True),0,1)
    err=actual-pred
    dist=np.maximum(abs(rx-x),abs(ry-y))
    cur=sample(curr,x,y)
    match=abs(sample(prev,x+bdx,y+bdy)-cur)
    fixed=abs(sample(prev,x,y)-cur)
    gate=smooth(.08,.30,phase)*(1-smooth(.25,.85,dist))*(1-smooth(.06,.22,match))
    gate*=smooth(.006,.035,fixed)*(1-smooth(.04,.18,abs(err)))
    gate*=1-smooth(.2,.8,np.hypot(bdx+dx,bdy+dy))
    if cut or np.hypot(bdx,bdy)<.08 or np.hypot(bdx,bdy)>16:gate*=0
    gate*=((x>=2)&(x<=w-3)&(y>=2)&(y<=h-3))
    out=np.clip(base+.65*gate*np.clip(err,-.09,.09),0,1)
    sl=np.s_[5:-5,5:-5]
    mse=lambda v: np.mean((v[sl]-truth[sl])**2)
    if hud:
        mask=(x>=33)&(x<=66)&(y>=23)&(y<=31)
        assert np.array_equal(base[mask],out[mask]),"fixed HUD changed"
    return mse(base),mse(out),float(np.max(abs(out-base)))

scenes={
    "diagonal":lambda x,y:.5+.45*np.tanh((x-.65*y-40)*1.5),
    "texture":lambda x,y:.5+.20*np.sin(2*np.pi*(.32*x+.13*y))+.15*np.sin(2*np.pi*(.12*x-.27*y)),
    "lines":lambda x,y:.5+.4*np.cos(2*np.pi*(.35*x-.27*y)),
    "flat":lambda x,y:np.full_like(x,.4,dtype=float),
}
if __name__=="__main__":
    for name,fn in scenes.items():
        for dx,dy in [(0.35,.2),(.5,.5),(1,0),(0,0)]:
            b,c,d=run(fn,dx,dy)
            gain=10*np.log10(b/c) if b>1e-14 and c>1e-14 else 0
            print(f"{name:10s} {dx:4.2f} {dy:4.2f} PSNR gain {gain:+.3f} dB max correction {d:.5f}")
            assert d<=.65*.09+1e-9
            if name=="flat" or dx in (0,1): assert d==0
            else: assert c<b, (name,dx,dy,b,c)
        assert run(fn,.35,.2,wrong=True)[2]==0
        assert run(fn,.35,.2,cut=True)[2]==0
        run(fn,.35,.2,hud=True)
