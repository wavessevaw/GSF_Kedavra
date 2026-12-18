from pathlib import Path
import csv,sys,statistics as st
d=Path(sys.argv[1])
models=sys.argv[2:] or ['hold','stable','camera','local','predict','consensus','hybrid']
rows={n:list(csv.DictReader((d/('run-'+n)/'frames.csv').open())) for n in models}
def mean(r,key):return st.mean(float(x[key]) for x in r)
print('MAE RGB8',*models)
for clip in sorted(set(r['clip'] for r in rows[models[0]])):
    print(clip,*(round(mean(z,'mae'),2) if (z:=[r for r in rows[m] if r['clip']==clip]) else '-' for m in models))
for m,rs in rows.items():
    for k in ('2','3'):
        r=[x for x in rs if x['m']==k]
        if not r:continue
        print(m,k,len(r),*[round(mean(r,i),3) for i in ('mae','bad32_pct','analysis_ms','output_ms')])
