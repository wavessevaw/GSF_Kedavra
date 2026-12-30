# SPDX-License-Identifier: GPL-3.0-or-later
"""Native RGB8 comparison. No generated frame ever enters a history."""
import os
import subprocess
import sys
from pathlib import Path
import numpy as np


def frames(path):
    return np.memmap(path, dtype=np.uint8, mode='r').reshape(-1,800,1280,4)


def render(root,model,case):
    scene,_,timing=case.partition('-')
    hz=int(scene[-2:])
    src=frames(root/'visual'/(scene+'.raw'))
    if timing.isnumeric():
        rate=int(timing)
        ticks=[(hz*i+rate-1)//rate for i in range(len(src)) if (hz*i+rate-1)//rate<len(src)]
    elif timing=='surge':
        ticks=[0,2,4,6,9,12,16,19,23,27,32,36,39,42,45,47,50,54,57,59,61,63]
    elif timing=='bursts':
        ticks=[0,2,4,6,9,14,16,19,21,25,30,32,35,39,42,44,46]
    elif timing=='uneven':
        ticks=[0,2,4,6,10,12,15,19,21,23,26,30,34,36,38,40,42,44,46]
    else:
        ticks=list(range(0,len(src),2))
    folder=root/model
    classic=model in ('pro','lite')
    if classic:
        assert not timing
    args=([folder/'classic',folder,str(hz)] if classic else
          [folder/'trace',folder,str(hz//2),*map(str,ticks)])
    proc=subprocess.run(args,input=src[ticks].tobytes(),capture_output=True,
                        env={**os.environ,'KFG_REPLAY_SPARE':os.getenv('KFG_REPLAY_SPARE','1'),'KFG_REPLAY_PRESENT':'1','KFG_REPLAY_HZ':str(hz)})
    (folder/(case+'.log')).write_bytes(proc.stderr)
    if proc.returncode:
        raise RuntimeError(proc.stderr.decode()[-1500:])
    stream=iter(np.frombuffer(proc.stdout,np.uint8).reshape((-1,800,1280,4)))
    filtered={int(x.split()[1]) for x in proc.stderr.decode().splitlines() if x.startswith('E ')}
    prev=src[0]
    with (folder/(case+'.raw')).open('wb') as out:
        if classic:
            # Give Pro/Lite an ideal slot each. Compare *pictures*, not
            # their queue depth or any invented hardware delivery times.
            prev.tofile(out)
            for index in ticks[:-1]:
                src[index].tofile(out)
                next(stream).tofile(out)
        else:
            for line in proc.stderr.decode().splitlines():
                if not line.startswith("T "):continue
                _,tick,index,mode,*_=line.split()
                t,j=int(tick),int(index)
                assert out.tell()==t*1280*800*4
                prev=next(stream) if t in filtered else src[ticks[j]] if mode=='N' else src[ticks[j-1]] if mode=='C' else prev if mode=='R' else next(stream)
                prev.tofile(out)
        assert out.tell()==(ticks[-1]+1)*1280*800*4
    assert next(stream,None) is None
    print(model,case,ticks[-1]+1,flush=True)


if __name__=='__main__':
    for case in sys.argv[3:]:
        render(Path(sys.argv[1]).resolve(),sys.argv[2],case)
