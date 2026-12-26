#!/usr/bin/env python3
"""Compares two rhitest runs picture by picture.

    compare.py <reference.ppm> <other.ppm> [tolerance [percent]]

A pixel differs when a channel is off by more than the tolerance (2). The runs
match when no picture has more than the given percentage (0.5) of such pixels.
RHITEST_DIFF=<n> writes picture n of both runs, and where they differ, to
diff.ppm. RHITEST_FRAMES=<file> names the frames the other run has pictures of,
one number a line, where it did not draw them all: those of the reference are
compared.

Of the picture that differs most it says by how much and where, and how many of
the pixels are no colour that is beside them in the reference: another
rasterizer moves edges by a pixel at most, and what it draws there is between
the colours on both sides.
"""
import os
import sys

import numpy as np


def pictures(path):
    with open(path, 'rb') as f:
        while f.readline():
            width, height = map(int, f.readline().split())
            f.readline()
            yield np.frombuffer(f.read(width * height * 3), np.uint8).reshape(height, width, 3)


def describe(x, y, tolerance):
    """What a difference looks like, for where only text can be read"""
    x, y  = x.astype(int), y.astype(int)
    diff  = np.abs(x - y).max(axis=2)
    padded = np.pad(x, ((1, 1), (1, 1), (0, 0)), mode='edge')
    around = [padded[1 + v:1 + v + x.shape[0], 1 + h:1 + h + x.shape[1]] for v in (-1, 0, 1) for h in (-1, 0, 1)]
    low, high = np.minimum.reduce(around), np.maximum.reduce(around)
    stray = (diff > tolerance) & ((y < low - tolerance) | (y > high + tolerance)).any(axis=2)
    rows, columns = np.nonzero(diff > tolerance)
    print('  off by more than ' + ', '.join('%d: %d' % (n, (diff > n).sum()) for n in (tolerance, 8, 32, 96))
          + '; %d no colour that is beside them' % stray.sum())
    print('  in columns %d-%d and rows %d-%d of %dx%d' % (columns.min(), columns.max(), rows.min(), rows.max(),
                                                          x.shape[1], x.shape[0]))
    for what, mask in (('any', diff > tolerance), ('no edge', stray)):
        rows, columns = np.nonzero(mask)
        for i in np.linspace(0, len(rows) - 1, min(6, len(rows))).astype(int):
            print('  %s: %d,%d %s against %s' % (what, columns[i], rows[i], x[rows[i], columns[i]].tolist(),
                                                y[rows[i], columns[i]].tolist()))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    tolerance = int(sys.argv[3]) if len(sys.argv) > 3 else 2
    limit = float(sys.argv[4]) if len(sys.argv) > 4 else 0.5
    a, b = list(pictures(sys.argv[1])), list(pictures(sys.argv[2]))
    if os.environ.get('RHITEST_FRAMES'):
        with open(os.environ['RHITEST_FRAMES']) as f:
            drawn_frames = [int(line) for line in f]
        if not drawn_frames or max(drawn_frames) >= len(a):
            sys.exit('%s names frames the reference does not have' % os.environ['RHITEST_FRAMES'])
        a = [a[i] for i in drawn_frames]
    worst, worst_at, identical, failed = 0.0, 0, 0, len(a) != len(b) or not a
    drawn = 0
    if failed:
        print('%d pictures against %d' % (len(a), len(b)))
    for i, (x, y) in enumerate(zip(a, b)):
        if x.shape != y.shape:
            print('picture %d: %s against %s' % (i, x.shape, y.shape))
            failed = True
            continue
        diff = np.abs(x.astype(int) - y).max(axis=2)
        off = 100.0 * (diff > tolerance).mean()
        identical += not diff.any()
        drawn += x.any()
        if off > worst:
            worst, worst_at = off, i
        if os.environ.get('RHITEST_DIFF') == str(i):
            mask = np.repeat((np.minimum(diff * 8, 255)).astype(np.uint8)[:, :, None], 3, axis=2)
            out = np.concatenate([x, y, mask], axis=1)
            with open('diff.ppm', 'wb') as f:
                f.write(b'P6\n%d %d\n255\n' % (out.shape[1], out.shape[0]) + out.tobytes())
    failed = failed or worst > limit
    print('%s: %d pictures (%d not black), %d identical, at most %.3f%% of pixels off by more than %d (picture %d)'
          % ('DIFFERENT' if failed else 'ok', len(a), drawn, identical, worst, tolerance, worst_at))
    if worst > limit:
        describe(a[worst_at], b[worst_at], tolerance)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
