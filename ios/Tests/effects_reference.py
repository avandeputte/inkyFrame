"""The app's photo effects (ios/Core/Effects.swift), step for step, in whole numbers.

make_vectors.py runs these on a small test picture and the Swift tests must get the same inks.
"""

import numpy

BLACK, WHITE, YELLOW, RED, BLUE, GREEN = range(6)


def box(a, r):
    """Mean over a (2r+1) square, edges repeated, rounded to nearest."""
    a = a.astype(numpy.int64)
    for axis in (1, 0):
        pad = [(r + 1, r) if i == axis else (0, 0) for i in range(a.ndim)]
        sums = numpy.cumsum(numpy.pad(a, pad, mode="edge"), axis=axis)
        n = a.shape[axis]
        a = numpy.take(sums, numpy.arange(2 * r + 1, 2 * r + 1 + n), axis=axis) - numpy.take(sums, numpy.arange(n), axis=axis)
    n = (2 * r + 1) ** 2
    return (a + n // 2) // n


def soft_luma(rgb):
    """Brightness from 0 to 255, a little blurred, the darkest 2% at 0 and the brightest 2% at 255."""
    l = box((299 * rgb[..., 0] + 587 * rgb[..., 1] + 114 * rgb[..., 2] + 500) // 1000, 2)
    counts = numpy.bincount(l.ravel(), minlength=256)
    total, seen, lo, hi = int(l.size), 0, None, 255
    for value in range(256):
        seen += int(counts[value])
        if lo is None and seen * 100 > 2 * total:
            lo = value
        if seen * 100 >= 98 * total:
            hi = value
            break
    lo = 0 if lo is None else lo
    span = max(hi, lo + 1) - lo
    table = numpy.array([min(((v - lo) * 255 + span // 2) // span, 255) if v > lo else 0 for v in range(256)])
    return table[l]


def dots(l, period):
    """A screen of round dots at 45 degrees; the darker `l`, the larger the dot. True inside a dot."""
    y, x = numpy.mgrid[0:l.shape[0], 0:l.shape[1]]
    half = period // 2
    ax, ay = (x + half) % period - half, (y + half) % period - half
    bx, by = x % period - half, y % period - half
    nearest = numpy.minimum(ax * ax + ay * ay, bx * bx + by * by)
    return nearest * 255000 < (255 - l) * period * period * 249


def pop_dots(rgb):
    l = soft_luma(rgb)
    out = numpy.full(l.shape, YELLOW)
    out[dots(numpy.minimum(l * 23 // 20, 255), 20)] = RED
    out[l < 77] = BLUE
    return out


def red_blue(rgb):
    l = soft_luma(rgb)
    x = numpy.mgrid[0:l.shape[0], 0:l.shape[1]][1]
    band = (x * 6 // l.shape[1]) % 2
    inside = dots(numpy.minimum(l * 11 // 10, 255), 14)
    out = numpy.full(l.shape, WHITE)
    out[inside & (band == 0)] = BLUE
    out[inside & (band == 1)] = RED
    out[l < 56] = BLACK
    return out


EFFECTS = {"popDots": pop_dots, "redBlue": red_blue}


def apply(name, rgb):
    """Ink indexes (black, white, yellow, red, blue, green) of `rgb` (height, width, 3 whole numbers)."""
    return EFFECTS[name](numpy.asarray(rgb, dtype=numpy.int64))
