# SPDX-License-Identifier: GPL-3.0-or-later
"""Read only rendered test frames and trace timing. Encode a silent 6x replay.
Run in the replay directory, V optionally points to temporary clock buffers.
"""
from pathlib import Path
from PIL import Image,ImageDraw,ImageFont
import numpy as np, cv2 as cv, subprocess as sp,sys,os
from replay102 import frames
cv.setNumThreads(1)
W,H=1920,1080
font=Path(os.environ.get('FONTS','/usr/share/fonts/truetype/dejavu'))
v=Path(os.environ.get('V','.'))
white='#f6f7ff';soft='#bfc0d6';lilac='#bf9dff';mint='#67edd1'
def label(g,x,y,txt,size,col=white,strong=False,right=False):
    f=ImageFont.truetype(str(font/('DejaVuSans-Bold.ttf' if strong else 'DejaVuSans.ttf')),size)
    g.text((x,y),txt,font=f,anchor='rt' if right else 'lt',fill=col)
def trace(k,m):
    lines=Path(m,k+'.log').read_text().splitlines()
    return [s.split() for s in lines if s.startswith('T ')]
def section(number,k,title,subtitle,xy,i0,end):
    clock=k.startswith('clock')
    src=frames(v/'truth.raw' if clock else Path('visual',k.split('-')[0]+'.raw'))
    a,b=[frames((v if clock else Path('.'))/m/(k+'.raw')) for m in ['base','final']]
    la,lb=[trace(k,m) for m in ['base','final']]
    bg=Image.new('RGB',(W,H),'#0e0e1b')
    g=ImageDraw.Draw(bg)
    label(g,42,33,'ECLIPSE    /    VECTOR     +     CONTINUUM',24,lilac,True)
    label(g,1878,32,'ПРОГРАММНЫЙ VULKAN     •     1280 × 800     •     ЗАМЕДЛЕНО В 6 РАЗ',21,soft,False,True)
    g.line((42,83,1878,83),'#353348',2)
    label(g,42,112,title,40,white,True)
    label(g,43,177,subtitle,26,soft)
    label(g,1876,119,f'0{number}   /   03',29,mint,True,True)
    for j,(tag,col) in enumerate([('Эталон · 90 ракурсов/с',white),('До · interp.1',lilac),('После · interp.2',mint)]):
        x=42+j*618
        g.line((x,244,x+599,244),col,4)
        label(g,x,267,tag,29,col,True)
    label(g,42,1006,'Один и тот же участок в масштабе 1:1',23,white,True)
    label(g,632,1007,'Расчётная последовательность 90 Гц, без замера экрана Steam Deck',22,soft)
    sx,sy=xy
    for i in range(i0,min(end,len(a),len(b))):
        assert la[i][4]==lb[i][4] and int(lb[i][1])==i
        n=i if clock else i-int(lb[i][4])
        im=bg.copy()
        for j,rgba in enumerate([src[n],a[i],b[i]]):
            x=42+j*618
            pix=rgba[:,:,:3]
            im.paste(Image.fromarray(cv.resize(pix,(600,375),interpolation=cv.INTER_AREA)),(x,325))
            im.paste(Image.fromarray(np.ascontiguousarray(pix[sy:sy+256,sx:sx+600])),(x,721))
        g=ImageDraw.Draw(im)
        for j in range(3):
            x=42+j*618
            g.rectangle([x+int(sx*600/1280),325+int(sy*600/1280),
                         x+int((sx+600)*600/1280),325+int((sy+256)*600/1280)],
                        outline='#ffffff',width=2)
        label(g,1876,1007,f'Такт  {i:02}',23,soft,False,True)
        g.line((42,1054,42+int(1836*(i+1-i0)/(min(end,len(a),len(b))-i0)),1054),mint,3)
        if i==6 or (clock and i==46):im.save('sample-'+k+'.png')
        yield im
if __name__=='__main__':
    args=['ffmpeg','-hide_banner','-loglevel','error','-y','-f','rawvideo','-pix_fmt','rgb24','-s','1920x1080','-r','15','-i','-',
          '-an','-vcodec','libx264','-preset','veryfast','-threads','2','-crf','15','-pix_fmt','yuv420p','-movflags','+faststart',sys.argv[1]]
    cases=[
        ('mix90-27','Бег и поворот  ·  27 FPS','Поворот до 180°/с, остановка и разворот. Следите за просветами между ветками.',(120,147),4,61),
        ('rifle90-25','Ближний объект  ·  25 FPS','Поворот до 240°/с. Макет движется отдельно от фона. Смотрите на границу справа.',(338,415),4,63),
        ('clock90-25','Равномерная панорама  ·  25 FPS','240°/с. У исходных кадров собственные метки времени. Эталон выровнен по средней задержке.',(476,250),6,70)]
    with sp.Popen(args,stdin=sp.PIPE) as enc:
        for index,case in enumerate(cases,1):
            for pic in section(index,*case):
                enc.stdin.write(pic.tobytes())
        enc.stdin.close()
        if enc.wait():raise SystemExit('encode failed')
