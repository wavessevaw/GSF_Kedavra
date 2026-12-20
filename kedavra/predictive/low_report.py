# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import csv,sys,statistics
root=Path(sys.argv[1])
modes=[s for s in sys.argv[2:] if not s.startswith('--')]
prefix='cap45-' if '--cap45' in sys.argv else 'trace-'
def load(m):
    rows={}
    for f in sorted((root/(prefix+m)).glob('*.csv')):
        with f.open() as stream:
            for r in csv.DictReader(stream):
                key=(r['scene'],r['fps'],r['tick'])
                if key in rows:
                    raise ValueError(f"{f}: duplicate {key}")
                rows[key]=r
    return rows
models={m:load(m) for m in modes}
if not models or not all(models.values()):
    raise SystemExit("No usable samples")
keys=sorted(models[modes[0]])
if any(sorted(rows)!=keys for rows in models.values()):
    raise SystemExit("Missing or unequal samples. Compare identical scenarios and traces.")
def show(name,sub):
    if not sub:return
    print(name,len(sub))
    for m in models:
        a=[models[m][k] for k in sub]
        print(m,*[round(statistics.mean(v),3) if (v:=[float(r[col]) for r in a if r[col]]) else '-' for col in 'mae bad32 temporal grid ghost missing border_sum'.split()],sum(int(r['repeat']) for r in a))
print('Model RGB-MAE bad32% temporal-G grid32 ghost missing border-sum repeats')
print('Phase breakdown uses the control schedule.')
for group in ('synthetic','freedoom','stress'):
    a=[k for k in keys if ('stress' if k[0].startswith('late') else 'freedoom' if k[0].startswith('freedoom') else 'synthetic')==group]
    show(group,a)
    for v in sorted(set(k[1] for k in a)):show(v,[k for k in a if k[1]==v])
    for v in 'BSPN':show(v,[k for k in a if models[modes[0]][k]['mode']==v])
for v in sorted(set(k[0] for k in keys)):show(v,[k for k in keys if k[0]==v])
