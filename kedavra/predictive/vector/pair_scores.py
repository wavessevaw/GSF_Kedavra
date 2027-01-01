# SPDX-License-Identifier: GPL-3.0-or-later
"""Report both all decisions and matched scene timestamps, without timing claims."""
import csv, sys
from pathlib import Path
from metrics import summary

def read(p):
    with p.open() as f:
        return list(csv.DictReader(f))

def score(old, new):
    writer=csv.writer(sys.stdout)
    writer.writerow(['scene','window','build','n','mae','abs_over30_pct','temporal_high_rms','grid_delta','flow_speed_error_pct','flow_error_p90','missing_green_pct','missing_wood_pct','bright_over40_on_tree_pct','false_colour_pct','contour'])
    for p in sorted(new.glob('*.csv')):
        if not (old/p.name).is_file() or p.stem=='layer':continue
        samples=[read(old/p.name),read(p)]
        matched=[{int(row['native']):row for row in rs} for rs in samples]
        common=sorted(set(matched[0])&set(matched[1]))
        for style in ('all','generated','aligned'):
            for tag,rs,table in zip(('3.0.0','3.0.0-interp.1'),samples,matched):
                if style=='generated':rs=[r for r in rs if r['mode'] in ('B','S','P')]
                elif style=='aligned':rs=[table[t] for t in common]
                vals=list(summary(rs))
                if style!='all':
                    for c in (2,4,5):vals[c]=float('nan')
                if 'leaf' not in rs[0]:
                    vals[6:10]=[float('nan')]*4
                writer.writerow([p.stem,style,tag,len(rs)]+[round(x,5) if x==x else '' for x in vals])
if __name__=='__main__':
    score(*map(Path,sys.argv[1:]))
