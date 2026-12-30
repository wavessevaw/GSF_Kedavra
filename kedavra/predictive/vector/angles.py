# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent measurement on output pixels. Ground truth stays outside the engine."""
import csv, math
from pathlib import Path
import cv2 as cv
import numpy as np
from replay102 import frames

def measure(model, key):
    cv.setNumThreads(1)
    scene=key.split('-')[0]
    src=frames(Path("visual",scene+".raw"))
    x,y=np.meshgrid(np.arange(-512,512,dtype='f')/800,np.arange(-108,108,3,dtype='f'))
    xx,yy=639.5+800*np.tan(x),399.5+y/np.cos(x)
    def pano(frame):
        return cv.remap(cv.cvtColor(frame,cv.COLOR_RGBA2GRAY),xx,yy,cv.INTER_LINEAR)
    def offset(prev,cur):
        c=cv.matchTemplate(prev,cur[:,320:704],cv.TM_CCOEFF_NORMED)[0]
        j=int(np.argmax(c))
        a,b,d=map(float,c[[max(0,j-1),j,min(j+1,len(c)-1)]])
        sub=.5*(a-d)/(a-2*b+d) if b>max(a,d) else 0
        return (j-320+sub)*180/(800*math.pi),b
    dest=Path(model,'angles')
    dest.mkdir(exist_ok=True)
    with (dest/(key+'.csv')).open('w') as f:
        out=csv.writer(f)
        out.writerow(('engine','slot','native','mode','identical','yaw_deg','correlation','native_deg','native_corr','error_deg'))
        for m in ['base', model]:
            path=Path(m,key)
            a=frames(path.with_suffix('.raw'))
            trace=[r.split() for r in path.with_suffix('.log').read_text().splitlines() if r.startswith('T ')]
            prev=ref=pano(src[0])
            for i,r in enumerate(trace):
                j=max(0,i-int(r[4]))
                t=pano(src[j]); b=pano(a[i])
                if i:
                    d,score=offset(prev,b); u,q=offset(ref,t)
                    same=int(np.array_equal(a[i,:,:,:3],a[i-1,:,:,:3]))
                    out.writerow((m,i,j,r[3],same,d,score,u,q,abs(d-u)))
                prev,ref=b,t
