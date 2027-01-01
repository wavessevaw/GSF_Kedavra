# SPDX-License-Identifier: GPL-3.0-or-later
"""Compute comparable scores from replay CSVs, without raw RGB images."""
from pathlib import Path
import numpy as np
from metrics import summary
import csv,sys
out=csv.writer(sys.stdout)
out.writerow(['scenario','version','slots_scored','mae','abs_over30_pct','temporal_high_rms','grid_delta','step_error_pct','flow_p90','green_missing_pct','wood_missing_pct','tree_brighter_by40_pct','false_colour_pct'])
for file in sorted(Path('final').glob('*-*.csv')):
    for tag in ('base','final'):
        with (Path(tag)/file.name).open() as f:
            rows=list(csv.DictReader(f))
        out.writerow([file.stem,tag,len(rows),*np.round(summary(rows)[:10],5)])
