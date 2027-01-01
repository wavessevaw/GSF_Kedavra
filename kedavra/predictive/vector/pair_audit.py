# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the output chronology of an interpolation-only replay."""
from collections import Counter
import csv
from pathlib import Path
import sys

def audit(file):
    sources = {}
    seen = Counter()
    part = None
    adjustments = {}
    last = -1
    changed = 0
    count = 0
    for raw in file.read_text().splitlines():
        r = raw.split()
        if not r:
            continue
        if r[0] == "ADJUST":
            adjustments[int(r[1])]=float(r[2])
        if r[0] == "PAIR":
            assert part is None
            part = r[1:]
        if r[0] != "T":
            continue
        i,j = int(r[1]), int(r[2])+1
        assert i == count
        count += 1
        if j not in sources:
            assert j == 1+len(sources)
            sources[j] = i
        mode = r[3]
        assert mode in ('N','C','B','S','R')
        seen[mode] += 1
        if mode in ('B','S'):
            assert part is not None
            slot,a,b,ta,tb = map(int,part[:5])
            hint = float(part[5])
            part = None
            target = i-int(r[4])
            assert (slot == i and a+1 == b and b <= j and
                    sources[a] == ta and sources[b] == tb and ta < target <= tb <= i)
            assert (mode == 'B') == (i == tb)
            phase = float(r[5])
            assert 0<phase<1
            if i in adjustments:
                assert abs(phase-adjustments.pop(i)) < 1e-5
                assert 0 < (target-ta)/(tb-ta)-phase < .14
            else:
                assert abs(phase-(target-ta)/(tb-ta)) < 1e-5
            target=ta+phase*(tb-ta)
            assert 0 < phase+hint < 1 and abs(hint) <= .075001
            changed += hint != 0
        else:
            assert part is None
            if mode == 'R':
                continue
            target = sources[j-(mode == 'C')]
        assert last < target <= i, (file,i,last,target)
        last = target
    assert count and part is None
    return (file.parent.name+"/"+file.stem,count,len(sources),seen['N']+seen['C'],seen['S']+seen['B'],seen['R'],changed)

if __name__ == '__main__':
    out = csv.writer(sys.stdout)
    out.writerow(['sequence','slots','arrivals','real_decisions','intermediate_decisions','holds','stick_adjustments'])
    for filename in sys.argv[1:]:
        out.writerow(audit(Path(filename)))
