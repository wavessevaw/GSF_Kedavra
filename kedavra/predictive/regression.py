"""Lossless 800p real-frame inputs with a synthetic controlled pan, stop and sight.
CLI: python3 regression.py REPLAY_DIR P2_SHADER_DIR [P1_SHADER_DIR]"""
from pathlib import Path
import numpy as np
import subprocess,sys,json
root=Path(sys.argv[1]).resolve()
shape=(800,1280,4)
f=root/'input/fast_pan.raw'
if f.exists():raw=np.memmap(f,mode='r',dtype=np.uint8).reshape((-1,*shape))
else:raw=np.frombuffer(subprocess.check_output([root/'replay','render','fast_pan']),dtype=np.uint8).reshape((-1,*shape))
def render(shader,kind,data,m):
    r=subprocess.run([root/'replay',shader,kind,str(m)],input=data.tobytes(),capture_output=True,timeout=240)
    if r.returncode:raise RuntimeError(r.stderr)
    return np.frombuffer(r.stdout,dtype=np.uint8).reshape((-1,*shape))
def shift(a,b):
    # Sparse alignment on the central region excluding the sight.
    ref=b[100:340:12,240:1040:10,:3].astype(float)
    return min(range(-72,73),key=lambda d:abs(a[100:340:12,240+d:1040+d:10,:3]-ref).mean())
def run(shaders,kind,m):
    # Hold exactly still after a 24 px/tick pan. Then reverse.
    inputs=raw[[0,m,2*m,2*m,m,0]].copy()
    y,x=np.ogrid[:800,:1280]
    masks=[((x-640)**2+(y-400)**2<=4, [255,255,255]),
           ((x-640)**2+(y-414)**2<=0, [0,255,32])]
    for mask,color in masks:inputs[:,mask,:3]=color
    pixels=render(shaders,kind,inputs,m)
    prog=pixels[:m-1]
    stop=pixels[m-1:2*(m-1)]
    moved=[shift(u,inputs[1]) for u in prog]
    recoil=[shift(u,inputs[2]) for u in stop]
    ink=trail=0
    for j,u in enumerate(prog,1):
        for mask,color in masks:
            ink+=int(np.any(u[mask,:3]!=color,axis=1).sum())
            # Find a transported copy anywhere in a 15x15 area centred on
            # the theoretical projection of the sight from either endpoint.
            for off in (j*24,(j-m)*24):
                yy,xx=np.where(mask)
                cx,cy=int(xx.mean())+off,int(yy.mean())
                crop=u[cy-6:cy+7,cx-6:cx+7,:3].astype(float)
                trail+=int((np.abs(crop-color).max(axis=2)<18).sum())
    result=dict(mode=kind,m=m,pan=moved,stop=recoil,off_target_ink=trail,damaged_sight=ink)
    print(json.dumps(result),flush=True)
    if kind=='bridge':
        assert moved==list(range(24,m*24,24)),result
        assert trail==0 and ink==0,result
        assert not any(recoil),result
for m in (2,3):
    if len(sys.argv)>3:run(Path(sys.argv[3]).resolve(),'predict',m)
    run(Path(sys.argv[2]).resolve(),'bridge',m)
