# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the same compositor clock and shader with and without pad hints against withheld 90 Hz views.
Pads are synthetic. The C++ regressor sees neither the mapping nor its delay.
"""
from pathlib import Path
import csv, os, subprocess, sys
import numpy as np
from orbit import shape, make

root,control,test=map(lambda s:Path(s).resolve(),sys.argv[1:4])
root.mkdir(parents=True,exist_ok=True)
n=181
u=np.zeros((n,6))
x=np.arange(n)
u[:,0]=np.interp(x,np.arange(0,181,5),
    [.21,.48,.9,.42,-.33,-.74,-.45,.29,.86,.54,-.58,-.34,.73,.47,.29,.82,
     .86,.86,0,0,-.8,-.4,.74,.5,-.4,-.86,-.86,0,0,.7,.7,-.81,-.81,0,.4,.7,.88])
# Hard release, hard reversal, two short smooth ramps in the second half.
u[88:97,0]=0; u[83:88,0]=.86; u[128:134,0]=-.86;u[134:141,0]=0
u[146:153,0]=.7;u[153:161,0]=-.81;u[161:167,0]=0
u[:,2]=np.sin(x*.183)*.3
cold='--pulse' in sys.argv
if cold:
    # Constant pan, abrupt release, no variance to fit a mapping.
    # A complete test only spans a few source frames per direction.
    n=48
    u=np.zeros((n,6))
    u[:13,0]=.75
    u[20:35,0]=-.75
ads='--ads' in sys.argv
lag=4 if ads else 2
action=u[:,0].copy()
if ads:
    # Different test world: inverted nonlinear left-stick turn, smoothed
    # camera, sudden ADS sensitivity change, recoil and an independently
    # moving foreground. Commands are the only evidence for the learner.
    u[:,[0,2]]=u[:,[2,0]]
    u[100:147,4]=.85
    u[136:141,5]=1
    action=-action*np.sqrt(np.abs(action))*(1-.5*(u[:,4]>.5))
    action[136:141]+=[.3,-.08,.04,-.2,.03]
    for i in range(1,n):action[i]=.65*action[i]+.35*action[i-1]
positions=np.cumsum(np.r_[np.zeros(lag+1),action[:n-lag-1]])*.86
positions-=positions.mean()
path=root/'views.raw'
with path.open('wb') as f:
    for frame in make('strafe' if ads else 'orbit',n,positions=positions):
        frame[399:402,639:642,:3]=255
        f.write(frame)
views=np.memmap(path,dtype='uint8',mode='r').reshape((-1,*shape))
np.savetxt(root/'axes.txt',u)
np.savetxt(root/'distractor.txt',np.random.default_rng(311).uniform(-1,1,(n,6))*[1,1,1,1,0,0])
def run(which,model):
    out=root/(key+which)
    env=os.environ.copy()
    env.pop('KFG_REPLAY_PAD',None)
    if which in ('active','unrelated'):
        env['KFG_REPLAY_PAD']=str(root/('axes.txt' if which=='active' else 'distractor.txt'))
    with out.open('wb') as f:
        res=subprocess.run([model/'trace',model,str(cap),*map(str,ticks)],
            input=views[ticks].tobytes(),stdout=f,stderr=subprocess.PIPE,env=env,check=True)
    lines=res.stderr.decode().splitlines()
    out.with_suffix('.log').write_text(res.stderr.decode())
    changes={int(r[1]):float(r[3]) for r in map(str.split,lines) if r[0]=='ADJUST'}
    pixels=iter(np.memmap(out,dtype=np.uint8,mode='r').reshape((-1,*shape)))
    prev=views[0]
    for line in lines:
        if not line.startswith('T '):continue
        _,k,j,mode,*_=line.split()
        k,j=int(k),int(j)
        prev=views[ticks[j]] if mode=='N' else views[ticks[j-1]] if mode=='C' else prev if mode=='R' else next(pixels)
        yield k,mode,prev,changes.get(k,0.),int(line.split()[4]),float(line.split()[5])
    assert next(pixels,None) is None
    out.unlink()

def metrics():
    lastA=lastB=0
    direct={}
    bridge_delta={}
    for a,b in zip(run('baseline',control),run(variant,test),strict=True):
        k,mode,A,_,delay,phase=a
        assert b[:2]==a[:2]
        _,_,B,delta,other_delay,other_phase=b
        assert delay==other_delay
        direct[k]=(mode,delta)
        same=np.array_equal(A,B)
        # A braked projection can change the next pair's two recovery
        # phases. Validate causality, sign and the exact 2:1 carry, then
        # require pixel identity at equal timing, even on a recovery pair.
        shift=other_phase-phase
        if shift:
            assert variant=='active' and mode in ('B','S') and shift<0,(key,k,shift)
            bridge=k if mode=='B' else k-1
            prev_mode,brake=direct[bridge-1]
            assert prev_mode=='P' and brake<0,(key,k,brake)
            if mode=='B':
                bridge_delta[k]=shift
            else:
                assert delay==2 and abs(2*shift-bridge_delta[bridge])<.00004,(key,k)
        if not delta and not shift and mode!='R':assert same,(key,k)
        if variant=='unrelated':assert same and not shift
        if mode in ('C','N'):assert not delta and not shift
        if ads and 100<=k<=116:assert not delta
        if variant=='unrelated':assert not delta
        if mode in ('N','R','C'):
            if mode!='R':assert same
        ref=views[max(0,k-delay),:,:,:3]
        ea=A[:,:,:3].astype('i2')-ref
        eb=B[:,:,:3].astype('i2')-ref
        if k>=ticks[2]:
            yield (k,mode,delta,int(not same),np.abs(ea).mean(),np.abs(eb).mean(),
                   np.abs(ea[:,:,1]-lastA).mean(),np.abs(eb[:,:,1]-lastB).mean(),
                   int(np.any(B[399:402,639:642,:3]!=255)))
        lastA=ea[:,:,1];lastB=eb[:,:,1]

for rate in map(float,[r for r in sys.argv[4:] if r not in ('--ads','--pulse')] or [22.5,20,25,30,45,-22.5]):
    variant='active' if rate>0 else 'unrelated'
    rate=abs(rate)
    cap=45
    ticks=np.ceil(np.arange(n)*90/rate).astype(int)
    ticks=ticks[ticks<n].tolist()
    key=f'{variant}-{int(rate*2)}-'
    rows=list(metrics())
    with (root/(key+'scores.csv')).open('w') as f:
        w=csv.writer(f)
        w.writerow('tick mode delta changed mae_off mae_on temporal_off temporal_on dot_error'.split())
        w.writerows(rows)
    for mode in ('all','P','B','S'):
        sub=[r for r in rows if mode=='all' or r[1]==mode]
        if not sub:continue
        print(key,mode,len(sub),'adjusted',sum(r[2]!=0 for r in sub),'changed',sum(r[3] for r in sub),
              'MAEoff/on temporalOff/On dot_error',np.round(np.mean([r[4:] for r in sub],axis=0),5),flush=True)
    if variant=='active' and not ads:assert any(r[3] for r in rows)
    if cold and variant=='active':
        assert any(r[3] for r in rows if r[0]<20), 'no first-turn correction'
        assert not any(r[-1] for r in rows), 'reticle changed'
path.unlink()
