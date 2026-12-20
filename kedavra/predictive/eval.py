"""Feed only real source frames to each Vulkan process. Score the same held-out times."""
import csv, subprocess, sys, math, hashlib
import numpy as np
from pathlib import Path
root=Path(sys.argv[1]).resolve()
model=sys.argv[2]
dest=root/('run-'+model)
dest.mkdir(exist_ok=True)
shape=(800,1280,4)
def score(a,b):
    e=a[:,:,:3].astype(np.float32)-b[:,:,:3]
    mse=(e*e).mean()
    return (np.abs(e).mean(),10*math.log10(255**2/max(1e-8,mse)),100*(np.max(np.abs(e),axis=2)>32).mean(),hashlib.sha256(a).hexdigest())
with (dest/'frames.csv').open('w') as f:
    out=csv.writer(f)
    out.writerow('clip m source phase analysis_ms output_ms mae psnr bad32_pct sha256 changes_pct'.split())
    for path in sorted((root/'input').glob('*.raw')):
        name=path.stem
        if sys.argv[3:] and name not in sys.argv[3:]:continue
        raw=np.memmap(path,dtype='uint8',mode='r').reshape((-1,*shape))
        for m in (2,3):
            keys=raw[::m]
            bridge=model.startswith(('p2','p3','p4','p5','p6','eclipse'))
            stable=model=='stable'
            if model!='hold':
                data=keys if stable or bridge else keys[:-1]
                p=subprocess.run([root/'replay',root/model,'stable' if stable else 'bridge' if bridge else 'predict',str(m)],input=data.tobytes(),capture_output=True)
                log=p.stderr.decode(errors='replace')
                (dest/f'{name}-{m}.log').write_text(log)
                if p.returncode:raise RuntimeError(log[-800:])
                times=[s.split() for s in log.splitlines() if s.startswith('COST ')]
                pixels=np.frombuffer(p.stdout,dtype=np.uint8).reshape((-1,*shape))
                assert len(times)==len(pixels)==(len(data)-1-int(bridge))*(m-1)
            for i in range(1,len(keys)-1):
                prev=keys[i]
                for j in range(1,m):
                    a=b='0'
                    if model=='hold':frame=prev
                    else:
                        index=(i-1+int(stable))*(m-1)+j-1
                        frame=pixels[index]
                        _,k,phase,a,b=times[index]
                        assert int(k)==i+int(stable) and int(phase)==j
                    out.writerow([name,m,i,j,a,b,*score(frame,raw[m*i+j]),100*np.any(prev[:,:,:3]!=frame[:,:,:3],axis=2).mean()])
                    prev=frame
            f.flush()
        print(model,name,flush=True)
