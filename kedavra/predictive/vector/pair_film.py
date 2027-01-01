# SPDX-License-Identifier: GPL-3.0-or-later
"""Slow visual review. Only show reference instants shared by both runs."""
from replay102 import frames
import numpy as np, cv2 as cv, sys, subprocess as sp
cv.setNumThreads(1)
key=sys.argv[1]
if key not in ('rush90-25','mix90-27','snap90-25','rush90-30'):sys.exit()
scene,fps=key.split('-')
tag={'rush90':'Yaw 240 deg/s','snap90':'Yaw 360 deg/s','mix90':'Forward + yaw 180 deg/s'}[scene]
src=frames('visual/'+scene+'.raw')
def take(folder):
    records=[s.split() for s in open(folder+'/'+key+'.log') if s.startswith('T ')]
    return {int(r[1])-int(r[4]):(int(r[1]),r[3]) for r in records if int(r[1])>=5},frames(folder+'/'+key+'.raw')
u,a=take('base')
v,b=take('final')
common=sorted(set(u)&set(v))
print(key,'timestamps',common,flush=True)
canvas=np.zeros((1000,1920,3),'uint8')
canvas[:]=(22,15,12)
def text(s,x,y,size,c=(243,238,238)):
    cv.putText(canvas,s,(x,y),cv.FONT_HERSHEY_DUPLEX,size,c,1,cv.LINE_AA)
text(tag+'   /   '+fps+' real FPS   /   90 Hz reference',23,36,.78)
text('Software Vulkan   /   matched scene time   /   6x slow',1180,36,.73,(191,178,180))
cap=['Reference 90','Vector 3.0.0','Interpolation only']
for i,t in enumerate(cap):text(t,i*640+23,87,.9,[(223,212,210),(102,185,252),(216,236,96)][i])
text('1:1 crop   /   two image depths, fine branches and sky',23,541,.72,(191,178,180))
proc=sp.Popen(['ffmpeg','-hide_banner','-loglevel','error','-y','-f','rawvideo','-pix_fmt','bgr24','-s','1920x1000','-r','15','-i','-','-an','-vcodec','libx264','-threads','2','-preset','veryfast','-crf','15','-pix_fmt','yuv420p',key+'.mp4'],stdin=sp.PIPE)
types={'B':'interpolated','S':'interpolated','N':'real','C':'real','P':'projected','R':'repeat'}
for j in common:
    canvas[53:100,350:625]=canvas[53:100,990:1265]=canvas[53:100,1630:1905]=(22,15,12)
    for i,(im,kind) in enumerate([(src[j],'t = %d'%j),(a[u[j][0]],types[u[j][1]]),(b[v[j][0]],types[v[j][1]])]):
        x=i*640
        text(kind,x+401,86,.74,(193,183,181))
        v3=cv.cvtColor(im,cv.COLOR_RGBA2BGR)
        canvas[106:506,x:x+640]=cv.resize(v3,(640,400),interpolation=cv.INTER_AREA)
        canvas[556:1000,x:x+640]=v3[80:524,150:790]
    canvas[106:,639:641]=canvas[106:,1279:1281]=(22,15,12)
    proc.stdin.write(canvas.tobytes())
proc.stdin.close()
assert not proc.wait()
