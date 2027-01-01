# SPDX-License-Identifier: GPL-3.0-or-later
"""Read the actual embedded constants. Exercise the order and blend bounds."""
from pathlib import Path
import numpy as np,re
text=(Path(__file__).resolve().parents[3]/'shaders/kfg_visibility.glsl').read_text()
fn=text[text.index('float coverageResidual'):text.index('vec3 visibleRay')]
vals=[list(map(float,x.split(','))) for x in re.findall(r'vec4\(([^()]*)\)',fn) if x.count(',')==3]
b,ls,ds,dx,dl,ph,out=np.asarray(vals,'f')
def mix(x,y,l,r,t):
    even=b+(l+r)*ls+abs(x-y)*ds
    odd=(x-y)*dx+(l-r)*dl+(2*t-1)*ph
    f=(np.maximum(even+odd,0)-np.maximum(even-odd,0))@out[:,None]
    u=np.clip((abs(x-y)-.055)/.105,0,1)
    return t+t*(1-t)*u*u*(3-2*u)*np.clip(f,-.90,.90)
n=120000
x,y,l,r,t=np.random.default_rng(411).random((5,n,1),dtype=np.float32)
a=mix(x,y,l,r,t)
assert np.all((a>=0)&(a<=1))
err=abs(a+mix(y,x,r,l,1-t)-1).max()
assert err<5e-7
assert np.all(mix(x,y,l,r,t*0)==0) and np.all(mix(x,y,l,r,1+t*0)==1)
print('FP32 residual, 28 constants,',n,'swaps, max weight symmetry error',err)
# Lower bound for the quadratic visual part. Both endpoints of an
# adjacent interval may receive independent corrections of up to .05.
p=np.linspace(.17,.75,2049)
g=.17*(1-.55*abs(1-2*p-.17))-.10
assert g.min()>0
print('Lower margin for two perturbed in-pair phases',g.min())
