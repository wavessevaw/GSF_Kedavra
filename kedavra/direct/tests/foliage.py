"""Generate a held-out *synthetic* coverage test, check optical phase timing against a prior tree."""
from pathlib import Path
import numpy as np
import sys, subprocess as sp, hashlib, os
lab=Path(sys.argv[1]).resolve()
old=Path(sys.argv[2]).resolve()
os.chdir(lab)
shape=(800,1280,4)
def trace(folder,ticks,hz,images):
    p=sp.run([folder/'trace',folder,'45',*map(str,ticks)],check=True,input=images[ticks].tobytes(),
             capture_output=True,env=dict(os.environ,KFG_REPLAY_HZ=str(hz)))
    return p.stdout,[l.split()[1:6] for l in p.stderr.splitlines() if l.startswith(b'T ')]
def packet(output,im,z):
    y,x=np.mgrid[:120,:192]*2+1
    y=y*800//240;x=x*1280//384
    grid=np.zeros((120,192,4),dtype='u1')
    zz=z[y,x]
    # From the scene renderer's synthetic ID pass. Never used at run time.
    depth=np.select([zz==0,zz==1,zz==2,zz==3,zz==4],[0,18536,18536,32768,32768],default=0)
    grid[:,:,0]=depth>>8;grid[:,:,1]=depth&255
    rgb=im[y,x,:3].astype('i')
    grid[:,:,2]=(rgb@[54,183,19]+128)>>8
    clean=zz!=255
    for a,b in [(0,1),(0,-1),(-1,0),(1,0)]:
        clean&=zz==z[y+a,x+b]
    grid[:,:,3]=clean*255
    output.write(im.tobytes());output.write(grid.tobytes())
for speed in (210,-165):
    sp.run(['./sweep',str(speed),'12','90','tree.raw','tree.ids'],check=True)
    imgs=np.memmap('tree.raw',dtype='u1',mode='r',shape=(12,*shape))
    ids=np.memmap('tree.ids',dtype='u1',mode='r',shape=(12,*shape[:2]))
    if speed==210 and len(sys.argv)==3:
        for hz,fps in [(90,25),(90,27),(90,30),(60,30)]:
            ticks=[round(i*hz/fps) for i in range(4)]
            base,steps=trace(old,ticks,hz,imgs)
            new,plan=trace(lab/'final',ticks,hz,imgs)
            assert steps==plan and len(new)==len(base) and len(new)>0,(hz,fps)
            print('same phases',hz,fps,ticks,len(new)//4096000,hashlib.sha256(new).hexdigest(),flush=True)
    with open('tree.bin','wb') as out:
        for i in range(7):packet(out,imgs[i],ids[i])
    p=sp.run(['./replay','final','tree.bin','tree.rgba'],capture_output=True)
    print(speed,p.stdout.decode(),p.stderr.decode()[-150:],flush=True)
    p.check_returncode()
    del imgs,ids
for file in ['tree.raw','tree.ids','tree.bin','tree.rgba']:Path(file).unlink()
