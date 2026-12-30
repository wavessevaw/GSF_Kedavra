# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the C++ prediction and gate to NumPy features and exported FP32 weights."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import numpy as np

here = Path(__file__).resolve().parent
root = here.parents[2]
src = root / 'gamescope/src/kfg'
header = (src / 'kfg_vector_weights.hpp').read_text()
weights = np.array(re.findall(r'-?\d+\.\d+e[+-]\d+(?=f)', header), dtype=np.float32)
bias = weights[-1]
rows = weights[:-1].reshape(-1, 10)
assert rows.shape == (12, 10)
n = 4096
rng = np.random.default_rng(43310)
prev = rng.standard_normal((3, n, 2)) * rng.uniform(.2, 60, (3, n, 1))
prev[1, :100] = prev[0, :100]  # steady motion
prev[:, 100:110] = 0
v0, v1, v2 = prev.astype(np.float32)
d0, d1 = rng.integers(2, 6, (2, n), dtype=np.int32)
h = rng.integers(1, d0 + 1, n)
probe = r"""
#include "kfg_vector.hpp"
#include <cstdio>
int main() {
    KfgVector a;
    unsigned h;
    while (std::scanf("%f%f%f%f%f%f%u%u%u", &a.v.x,&a.v.y,&a.w.x,&a.w.y,&a.u.x,&a.u.y,&a.v.dt,&a.w.dt,&h)==9) {
        a.v.mode = 1;
        a.u.dt = 2;
        a.inferred=0;
        float out=a.predict(float(h)/a.v.dt);
        std::printf("%.9g %u\n",out,a.inferred);
    }
}
"""
with tempfile.TemporaryDirectory(dir=here) as tmp:
    exe = str(Path(tmp) / 'probe')
    subprocess.run([os.environ.get('CXX', 'c++'), '-O3', '-ffast-math', '-std=c++17',
                    '-I', str(src), '-I', str(root / 'sched'), '-x', 'c++', '-', '-o', exe],
                   input=probe, text=True, check=True)
    data = '\n'.join(' '.join(map(str,r[:6])) + ' ' + ' '.join(map(str,r[6:].astype(int))) for r in np.column_stack((v0,v1,v2,d0,d1,h)))
    actual, called = np.loadtxt(subprocess.check_output([exe], input=data, text=True).splitlines()).T
# Reconstruct the training features independently of the C++ implementation.
def dot(a,b):
    return np.sum(a*b, axis=1)
r = np.linalg.norm(v0,axis=1)
sq = np.maximum(1,r)**2
x = np.column_stack((
    np.clip(1-dot(v1,v0)/sq,-2,1),
    np.clip(dot(v1-v2,v0)/sq,-2,2),
    np.clip((v1[:,0]*v0[:,1]-v1[:,1]*v0[:,0])/sq,-1,1),
    np.minimum(np.linalg.norm(v1-v2,axis=1)/np.maximum(1,r),2),
    np.minimum(r/48,1.5), h/d0,d0/5,d1/5,
)).astype(np.float32)
y = np.maximum(0, x@rows[:,:8].T+rows[:,8])@rows[:,9]+bias
mix = np.clip((np.abs(x[:,0])-.045)/.12,0,1)
eligible = (r>2)&(r<80)&(mix>0)
expected = h/d0 * np.where(eligible, 1+mix*(np.clip(y,.12,1.08)-1), 1)
np.testing.assert_array_equal(called,eligible)
np.testing.assert_allclose(actual,expected,rtol=0,atol=5.e-6)
print(f'cases={n} eligible={int(called.sum())} worst absolute horizon deviation={np.max(abs(actual-expected)):.7g}')
