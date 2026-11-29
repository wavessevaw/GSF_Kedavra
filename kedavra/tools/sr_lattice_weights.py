"""Regenerate or verify the 33 by 5 by 4 coefficients used by the 5:4 SR shader."""
import argparse
from pathlib import Path

import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', type=Path, help='verify the table in this GLSL file')
    args = parser.parse_args()
    centers = (np.arange(4)[:, None] + 0.5) * 1.25
    pixels = np.arange(5)

    def overlap(center):
        return 0.8 * np.clip(np.minimum(pixels + 1, center + 0.625)
                             - np.maximum(pixels, center - 0.625), 0, 1)

    rows = []
    for phase in np.linspace(-0.625, 0.625, 33):
        c = centers + phase
        forward = 0.9 * overlap(c) + 0.05 * (overlap(c - 1) + overlap(c + 1))
        dual = np.linalg.solve(forward @ forward.T + 0.04 * np.eye(4), forward).T
        for row in dual:
            rows.append('vec4(' + ', '.join(f'{value:.7f}' for value in row) + ')')
    table = 'const vec4 sr4Dual[165]=vec4[165](\n' + ',\n'.join(rows) + '\n);'
    if args.check:
        if table not in args.check.read_text():
            raise SystemExit('SR lattice weight mismatch')
    else:
        print(table)


if __name__ == '__main__':
    main()
