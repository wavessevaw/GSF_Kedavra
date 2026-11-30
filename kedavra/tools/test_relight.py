#!/usr/bin/env python3
"""CPU twin for Relight 2; no physical lighting or Deck timing claims."""
import numpy as np
from pathlib import Path
L = np.array([.2126,.7152,.0722])
def sm(a,b,x):
    t=np.clip((x-a)/(b-a),0,1)
    return t*t*(3-2*t)
def tap(y,dx,dy):
    h,w=y.shape
    x=np.clip(np.arange(w)+dx,0,w-1)
    v=np.clip(np.arange(h)+dy,0,h-1)
    x0=x.astype(int); x1=np.minimum(x0+1,w-1)
    v0=v.astype(int); v1=np.minimum(v0+1,h-1)
    fx=x-x0; fy=(v-v0)[:,None]
    return (1-fy)*((1-fx)*y[v0[:,None],x0]+fx*y[v0[:,None],x1])+fy*((1-fx)*y[v1[:,None],x0]+fx*y[v1[:,None],x1])
def relight(rgb):
    y=rgb@L; d=max(.5,rgb.shape[0]/800)
    n=.5*y; nw=np.full_like(y,.5); b=8*y; bw=np.full_like(y,8.)
    lo=np.ones_like(y); hi=np.zeros_like(y)
    for j in range(4):
        for i in range(4):
            v=tap(y,(i*6-9)*d,(j*6-9)*d)
            rw=1-sm(.10,.32,abs(v-y))
            nx=i in (1,2); ny=j in (1,2)
            w=rw*(3 if nx else 1)*(3 if ny else 1)
            b+=w*v; bw+=w
            if nx and ny:
                n+=rw*v; nw+=rw
                lo=np.minimum(lo,v); hi=np.maximum(hi,v)
    m=n/nw; b=b/bw; base=.65*m+.35*b
    conf=1-sm(.12,.38,hi-lo)
    shadow=sm(.06,.18,base)*(1-sm(.26,.48,base))
    light=sm(.28,.55,base)*(1-sm(.68,.92,base))
    shoulder=sm(.60,.95,base); fill=1-sm(.06,.20,base)
    form=np.clip((m-b)/(b+.15),-.35,.35)*conf
    gain=1+.075*fill-.14*shadow+.15*light-.10*shoulder+.18*form
    peak=rgb.max(-1)
    gain=np.minimum(gain,1+.65*(1-peak)/np.maximum(peak,.001))
    return np.clip(rgb*gain[...,None],0,1)
def check():
    src=np.full((800,160,3),.3); src[:,80:]=.7
    dst=relight(src)
    # Strong contrast edges must not create artificial rims on either flat.
    assert np.max(abs(dst[:,:80]-dst[400,20]))<1e-10
    assert np.max(abs(dst[:,80:]-dst[400,140]))<1e-10
    for v in [0,.02,.1,.3,.5,.75,1]:
        a=np.full((32,32,3),v); z=relight(a)
        assert np.isfinite(z).all() and z.min()>=0 and z.max()<=1
        assert np.ptp(z)<1e-10
        if v==0: assert z.max()==0
    rng=np.random.default_rng(42)
    a=rng.uniform(.03,.97,(80,120,3)); z=relight(a)
    assert np.isfinite(z).all() and z.max()<=1
    ratios=z/a
    assert np.max(np.ptp(ratios,axis=-1))<1e-10
    assert np.mean(abs(z-a))>.003
    text=(Path(__file__).resolve().parents[1]/"shaders/kfg_post.comp").read_text()
    assert "float gain = 1.0+0.075*fill" in text
    assert "float dContact" not in text
    print("Relight 2: strong step, flat fields, black, bounded output and RGB ratios passed")
if __name__=="__main__": check()
