# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare equally sampled 90 Hz Synthetic or Freedoom output to the P4 control.
Run after low.py for both models. Fail closed on data loss or extra repeats.
"""
import csv
import math
from pathlib import Path
import statistics
import sys

root=Path(sys.argv[1])
control,candidate=sys.argv[2:4]
scenes=set("orbit strafe track accelerate slow whip reverse brake shake grain".split())
games=set("freedoom1 freedoom2 freedoom1b freedoom2b".split())
cols="mae bad32 temporal grid ghost missing repeat border_sum".split()
cap45='--cap45' in sys.argv
prefix='cap45-' if cap45 else 'trace-'

def load(model,subset,rate):
    data={}
    for scene in sorted(subset):
        path=root/(prefix+model)/f'{scene}-{rate}.csv'
        with path.open() as f:
            rows=list(csv.DictReader(f))
        ticks=[int(row['tick']) for row in rows]
        size=(96 if scene.endswith('b') else 107) if scene in games else 27
        # The offline trace ends at the last actual native arrival.
        last=(180*((size-1)*rate//180)+rate-1)//rate
        assert ticks==list(range((360+rate-1)//rate,last+1)),path
        for r in rows:
            assert r['scene']==scene and float(r['fps'])==rate/2
            assert all(math.isfinite(float(r[c])) for c in cols if c not in ('ghost','missing') or scene not in games)
            data[scene,int(r['tick'])]=r
    return data

def check(label,subset,rate,metrics):
    a=load(control,subset,rate)
    b=load(candidate,subset,rate)
    assert a.keys()==b.keys()
    for k in a:
        assert a[k]['delay']==b[k]['delay'],k
        if not cap45:
            assert a[k]['mode']==b[k]['mode'] and a[k]['phase']==b[k]['phase'],k
        if a[k]['mode'] in ('N','C'):
            assert a[k]['mode']==b[k]['mode'] and a[k]['mae']==b[k]['mae'],k
    def avg(rows,c):
        return statistics.fmean(float(r[c]) for r in rows.values())
    for col in metrics+['repeat']:
        assert avg(b,col)<=avg(a,col),(label,rate/2,col,avg(a,col),avg(b,col))
    print("PASS",label,rate/2,len(a),"slots",*metrics,"repeat")

for r in ([45] if cap45 else [40,45,50]):
    check("synthetic",scenes,r,"mae bad32 temporal grid ghost missing".split())
    if '--games' in sys.argv:
        check("Freedoom",{'freedoom1','freedoom2'} if cap45 else games,r,"temporal grid".split())
