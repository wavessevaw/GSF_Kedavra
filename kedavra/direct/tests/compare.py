"""One to one comparison of raw Vulkan replay bytes. No image processing."""
from pathlib import Path
from PIL import Image,ImageDraw,ImageFont
import numpy as np
import sys
lab,output=map(Path,sys.argv[1:3])
def read(name):return np.memmap(lab/name,mode='r',dtype='u1',shape=(2,3,800,1280,4))
a,b=read('mode1.rgba'),read('mode4.rgba')
assert np.array_equal(a[:,:2],b[:,:2])
im=Image.new('RGB',(1496,890),'#101019')
dr=ImageDraw.Draw(im)
font=lambda n,bold=False:ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans'+('-Bold' if bold else '')+'.ttf',n)
dr.text((30,22),'ECLIPSE   /   DIRECT',font=font(24,True),fill='#c7afff')
dr.text((1465,23),'Vulkan  ·  lavapipe     /     1280 × 800     /     165°/с     /     30 → 90 Гц',font=font(20),fill='#c6bedc',anchor='ra')
dr.line((30,68,1466,68),fill='#4c415d')
for j,(label,src) in enumerate(zip(['Оптический путь','С глубиной','Глубина и векторы','Эталон сцены'],(a[:,1],a[:,2],b[:,2],a[:,0]))):
    x=30+j*363
    dr.text((x,83),label,font=font(21,True),fill=('#ddd3ff' if j in (1,2) else '#f7f6ff'))
    for k in range(2):
        y=124+351*k
        im.paste(Image.fromarray(src[k,220:522,680:1027,:3]),(x,y))
        val=np.abs(src[k,:,:,:3].astype(float)-a[k,0,:,:,:3]).mean()
        label='Фаза '+str(k+1)+'/3'+('     •     MAE RGB  %.2f'%val if j<3 else '     •     Рендер')
        dr.text((x,y+310),label,font=font(17),fill='#d4cce1')
dr.line((30,827,1466,827),fill='#4c415d')
dr.text((30,843),'Синтетический тест. Фрагменты 1:1, одна и та же область. Ошибка рассчитана по полному кадру в шкале 0–255.',font=font(19),fill='#ddd3ff')
im.save(output)
