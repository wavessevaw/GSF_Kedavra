# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarise pre-encoding measured frames, not container time or driver throughput."""
from pathlib import Path
import numpy as np
from collections import Counter
import csv,sys
from metrics import summary
root=Path(sys.argv[1])
w=csv.writer(sys.stdout,lineterminator='\n')
w.writerow('scenario,case,engine,scope,n,lag_ticks_mean,native,carry,repeat,bridge,settle,projection,A_project,A_retimed,B_synthetic,MLP_evals_total,luma_mae,large_error_pct,texture_error_rms,grid_excess_y,LK_speed_deviation_pct,LK_flow_err_p90_mean,leaf_miss_pct,wood_miss_pct,bright_hole_pct,false_color_pct,weapon_contour_mae,yaw_error_deg,poor_correlation_n,moving_exact_repeats,moving_n'.split(','))
def avg(a):return sum(a)/len(a) if a else float('nan')
def val(v):return round(float(v),5) if np.isfinite(v) else ''
for scenario,prefix in [('standard',''),('limited','limited-'),('phone','phone/')]:
    for path in sorted((root/(prefix+'final')).glob('*.csv')):
        k=path.stem
        other=root/(prefix+'base')/path.name
        if not other.exists():continue
        ang=path.parent/'angles'/path.name
        angles=list(csv.DictReader(ang.open())) if ang.exists() else []
        for m,p in zip(('base','final'),(other,path)):
            rows=list(csv.DictReader(p.open()))
            yaw={int(a['slot']):a for a in angles if a['engine']==m}
            tr={int(a[1]):a for a in (line.split() for line in p.with_suffix('.log').read_text().splitlines()) if a[0]=='V'}
            for label,rr in [('all',rows),('generated',[r for r in rows if r['mode'] in 'BSP']),('projected',[r for r in rows if r['mode']=='P'])]:
                if not rr:continue
                dist=Counter(r['mode'] for r in rr)
                a=summary(rr)
                if 'leaf' not in rr[0]:a[6:10]=np.nan
                data=[yaw[int(r['i'])] for r in rr if int(r['i']) in yaw]
                moving=[x for x in data if abs(float(x['native_deg']))>.25]
                yc=([val(avg([float(x['error_deg']) for x in data])),
                    sum(float(x['correlation'])<.4 for x in data),
                    sum(int(x['identical']) for x in moving),len(moving)] if data else ['']*4)
                cls=Counter(tr[int(r['i'])][2]+r['mode'] for r in rr) if tr else None
                vec=[cls['AP'],cls['AB']+cls['AS'],cls['BP']+cls['BB']+cls['BS'],int(tr[max(tr)][8]) if label=='all' else ''] if tr else ['']*4
                w.writerow([scenario,k,{'base':'Sonic','final':'Vector'}[m],label,len(rr),val(avg([int(r['lag']) for r in rr])),
                    *(dist[t] for t in 'NCRBSP'),*vec,*map(val,a),*yc])
