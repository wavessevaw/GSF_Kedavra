# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarise low.py --cap45 --clock outputs and check the constant-pan fixture.
Compare the same evaluation instants, including real and repeated slots.
Run stability.py DIR CANDIDATE [BASELINE] [--check] after rendering both clips.
"""
import csv
from pathlib import Path
import statistics
import sys

def load(folder):
    result = {}
    for scene in ("cloak","cross"):
        for rate in (40,45,50):
            with (folder/f"{scene}-{rate}.csv").open() as f:
                rows = list(csv.DictReader(f))
            assert rows and set("BNSP").issubset({r["mode"] for r in rows})
            result[(scene,rate)] = rows
    return result

def main():
    directory = Path(sys.argv[1])
    models = [m for m in sys.argv[2:] if m != "--check"]
    sets = [load(directory/("cap45-"+m)) for m in models]
    metrics = ("mae", "bad32", "temporal", "grid", "ghost", "missing", "repeat")
    for scene in ("cloak","cross"):
        ticks = None
        for model,data in zip(models,sets):
            rows = [r for (name,_),items in data.items() if name==scene for r in items]
            instants = [(r["fps"],r["tick"],r["delay"]) for r in rows]
            if ticks is not None:
                assert ticks==instants
            ticks=instants
            values = [statistics.mean(float(r[k]) for r in rows) for k in metrics]
            print(scene,model,len(rows), *[f"{k}={v:.5f}" for k,v in zip(metrics,values)])
    if "--check" in sys.argv:
        # The pan in occlusion.py is 14.58 analysis pixels per display
        # tick. A missed fit or a coarse derivative on the *next* tick
        # used to cause a visible one-slot jump near the hood.
        path=directory/("cap45-"+models[0])/"cloak-45.txt"
        held=[]
        for line in path.read_text().splitlines():
            if line.startswith("T "):
                t=line.split()
                if int(t[1])>=12 and t[3]=="P":
                    held.append((float(t[8]),float(t[10])))
        assert held and all(51<x<66 and k>20 for x,k in held),held
        assert all(float(r["mae"]) < 16 for r in sets[0]["cloak",45]
                   if r["mode"]=="P" and int(r["tick"])>=12)
        print("PASS steady camera direction, support and projection continuity")

if __name__=="__main__":
    main()
