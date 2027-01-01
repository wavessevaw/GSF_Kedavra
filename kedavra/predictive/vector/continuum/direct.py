# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline value-of-information test. No Vulkan hooks or game memory access.
Compare two endpoint-only pose models on the mixed-motion sweep. Exact source
yaw and layer IDs are privileged data normally missing from Gamescope.
"""
import numpy as np
from pathlib import Path
import cv2 as cv
import sys,csv
from replay102 import frames
cv.setNumThreads(1)
W,H,F=1280,800,800.
x=np.arange(W,dtype='f')[None,:]-639.5
y=np.arange(H,dtype='f')[:,None]-399.5
theta=np.arctan(x/F)
height=y*np.cos(theta)
def producer(i):
    # Same discrete producer animation as sweep -180. Only called for
    # source A and source B, never for a missing target pose.
    a=i if i<27 else 26 if i<32 else 26-.85*(i-31) if i<60 else 2.2
    return np.array([np.deg2rad(2*(a-13)),.036*(a-12)],dtype='f')
def sample(data,pose,d,layer):
    image,mask,source=data
    scale=(1.-pose[1]/d)/(1.-source[1]/d)
    u=scale*(theta+pose[0])-source[0]
    xx=639.5+F*np.tan(u)
    yy=399.5+height*scale/np.cos(u)
    valid=(xx>=0)&(xx<=W-1)&(yy>=0)&(yy<=H-1)
    xx=np.broadcast_to(xx,yy.shape).copy()
    if layer is not None:
        kind=cv.remap(mask,xx,yy,cv.INTER_NEAREST)
        valid&=(kind==0) if layer==0 else ((kind==layer)|(kind==layer+1))
    return cv.remap(image,xx,yy,cv.INTER_LINEAR),valid
def pair(left,right,t,with_layers):
    assert 0<t<1
    pose=left[2]*(1.-t)+right[2]*t
    def resolve(d,layer):
        a,u=sample(left,pose,d,layer)
        b,v=sample(right,pose,d,layer)
        both=cv.addWeighted(a,1.-t,b,t,0.)
        both[u&~v]=a[u&~v]
        both[v&~u]=b[v&~u]
        return both,u|v
    im,valid=resolve(8.,None)
    fallback=(left if t<.5 else right)[0]
    im[~valid]=fallback[~valid]
    if with_layers:
        for d,kind in [(15.,0),(8.,1),(4.,3)]:
            surface,valid=resolve(d,kind)
            im[valid]=surface[valid]
    return im
def main(model):
    src=frames('visual/mix90.raw')
    masks=np.memmap('visual/mix90.alpha',mode='r',dtype='uint8').reshape(-1,H,W)
    def data(i):return cv.cvtColor(src[i],cv.COLOR_RGBA2GRAY),masks[i],producer(i)
    slots={}
    out=csv.writer(sys.stdout)
    out.writerow(['slot','source_a','source_b','phase','pose_only_mae','pose_layers_mae'])
    for line in Path(model,'mix90-27.log').read_text().splitlines():
        p=line.split()
        if p[0]=='PAIR':
            slots[int(p[1])]=tuple(map(int,p[4:6]))
        elif p[0]=='T' and int(p[1])>=5 and p[3] in ('S','B'):
            i=int(p[1]);a,b=slots.pop(i);t=float(p[5])
            assert a<i-int(p[4])<b<=i
            left,right=data(a),data(b)
            pictures=[pair(left,right,t,rich) for rich in (False,True)]
            ref=cv.cvtColor(src[i-int(p[4])],cv.COLOR_RGBA2GRAY)
            out.writerow([i,a,b,t,*[cv.absdiff(pic,ref).mean() for pic in pictures]])
if __name__=='__main__':main(sys.argv[1])
