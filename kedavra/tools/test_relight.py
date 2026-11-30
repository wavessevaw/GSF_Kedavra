#!/usr/bin/env python3
"""Light Transport numerical controls; approximate linear light, not physical radiance."""
import numpy as np
from pathlib import Path
L=np.array([.2126,.7152,.0722])
def sm(a,b,x):
    t=np.clip((x-a)/(b-a),0,1)
    return t*t*(3-2*t)
def tap(rgb,dx,dy):
    h,w=rgb.shape[:2]
    x=np.clip(np.arange(w)+dx,0,w-1); y=np.clip(np.arange(h)+dy,0,h-1)
    x0=x.astype(int); x1=np.minimum(x0+1,w-1)
    y0=y.astype(int); y1=np.minimum(y0+1,h-1)
    fx=(x-x0)[None,:,None]; fy=(y-y0)[:,None,None]
    s=(1-fy)*((1-fx)*rgb[y0[:,None],x0]+fx*rgb[y0[:,None],x1])+fy*((1-fx)*rgb[y1[:,None],x0]+fx*rgb[y1[:,None],x1])
    return s*s
def relight(rgb):
    rgb=np.asarray(rgb,dtype=np.float64)
    c=rgb*rgb; y=c@L; d=max(.5,rgb.shape[0]/800)
    def tint(v):return v/np.maximum(v.max(-1,keepdims=True),.001)
    al=tint(c); flux=np.zeros_like(c); strength=np.zeros_like(y); near=np.zeros_like(c)
    for dx,dy in [(18,0),(-18,0),(0,18),(0,-18),(13,13),(-13,13),(13,-13),(-13,-13)]:
        s=tap(rgb,dx*d,dy*d); v=s@L; diff=v-y; gate=1-sm(.22,.62,abs(diff))
        e=np.maximum(diff-.012,0)*gate
        flux+=s*(e/(v+.025))[...,None]; strength+=sm(.015,.09,diff)*gate
    for dx,dy in [(5,0),(-5,0),(0,5),(0,-5),(4,4),(-4,4),(4,-4),(-4,-4)]:
        s=tap(rgb,dx*d,dy*d);v=s@L;diff=v-y
        same=1-sm(.16,.55,np.max(abs(tint(s)-al),axis=-1))
        e=np.maximum(diff-.006,0)*(1-sm(.16,.48,abs(diff)))*same
        near+=s*(e/(v+.025))[...,None]
    recv=sm(.004,.035,y)*(1-sm(.22,.58,y));support=sm(.8,3.8,strength)
    delta=.58*recv[...,None]*support[...,None]*(flux/8)*(.55+.45*al)+.22*recv[...,None]*(near/8)*(.35+.65*al)
    cap=np.minimum(.045,.28*y+.007)
    delta*=np.minimum(1,cap/np.maximum(delta@L,1e-6))[...,None]
    delta=np.minimum(delta,.75*(1-c))
    return np.sqrt(np.clip(c+delta,0,1))
def check():
    for v in [0,.02,.1,.3,.5,.75,1]:
        a=np.full((64,64,3),v);z=relight(a);assert np.max(abs(a-z))<1e-9
    a=np.full((800,100,3),.25);a[:,50:]=[.8,.55,.3]
    z=relight(a);v=z[400,45]-a[400,45]
    assert v[0]>v[1]>v[2]>0
    assert np.max(abs(z[:,0]-a[:,0]))<1e-9
    a=np.full((800,100,3),0.);a[:,50:]=1.;z=relight(a)
    assert np.max(abs(a-z))<1e-9
    a=np.random.default_rng(42).uniform(0,1,(64,80,3));z=relight(a)
    assert np.isfinite(z).all() and z.max()<=1 and np.min(z-a)>-1e-9
    assert np.max((z*z-a*a)@L)<=.0450001
    text=(Path(__file__).resolve().parents[1]/"shaders/kfg_post.comp").read_text()
    assert "float cap=min(0.045,0.28*y+0.007)" in text and "vec3 bounce=0.58" in text
    assert "float dContact" not in text and "float gain = 1.0+0.075*fill" not in text
    print("Light Transport: flat, black/white edge, donor color transfer, locality, bounded positive delta passed",v)
if __name__=="__main__":check()
