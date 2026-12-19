#!/usr/bin/env python3
"""Generates data/exact-window-means.json, the expected window statistics of AnalyticsWindowStats.qtest.

An oracle independent of the Qore implementation: exact rational arithmetic (fractions.Fraction) and Python's
correctly rounded conversion of a rational to a float, with the two rounding steps of the contract written out:
    sum  = RN(exact sum of the finite values)
    mean = RN(sum / n)                              when sum is finite
    mean = RN(RN(exact sum * 2^-64) / n) * 2^64     when the exact sum of finite values rounds beyond the floats
    NaN, or both infinities in the window -> sum and mean NaN; an infinity of one sign -> sum and mean of its sign
For each stream and window size W, the statistics of the window of at most W values that ends at each position, and
of the window of at most W - 1 values that ends one position before the end (the rate of change at a flush).

Run: python3 -I gen-exact-window-means.py > data/exact-window-means.json

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from fractions import Fraction
import json
import math
import random
import sys

DMAX = sys.float_info.max
TINY = math.ldexp(1.0, -1074)
MIN_NORMAL = math.ldexp(1.0, -1022)


def rn(q):
    """Rounds an exact rational to the nearest float (ties to even); +/-inf beyond the floats"""
    try:
        return float(q)
    except OverflowError:
        return math.inf if q > 0 else -math.inf


def stats(window):
    finite = [x for x in window if math.isfinite(x)]
    has_nan = any(math.isnan(x) for x in window)
    pinf = any(x == math.inf for x in window)
    ninf = any(x == -math.inf for x in window)
    if has_nan or (pinf and ninf):
        return math.nan, math.nan
    if pinf:
        return math.inf, math.inf
    if ninf:
        return -math.inf, -math.inf
    exact = sum((Fraction(x) for x in finite), Fraction(0))
    s = rn(exact)
    n = len(window)
    if math.isinf(s):
        mean = (rn(exact / 2 ** 64) / n) * 2.0 ** 64
    else:
        mean = s / n
    return s, mean


def text(x):
    if math.isnan(x):
        return "nan"
    if math.isinf(x):
        return "inf" if x > 0 else "-inf"
    return repr(x)


def case(name, values, windows):
    out = {"name": name, "values": [text(v) for v in values], "windows": []}
    for w in windows:
        ends = []
        for i in range(len(values)):
            s, m = stats(values[max(0, i - w + 1):i + 1])
            ends.append([text(s), text(m)])
        last = values[max(0, len(values) - w):]
        flush_prev = stats(last[:-1])[1] if len(last) > 1 else None
        out["windows"].append({"w": w, "ends": ends, "flush_prev": None if flush_prev is None else text(flush_prev)})
    return out


def random_stream(rng, length):
    """Values of all magnitudes and both signs, exact negatives of earlier values, and some special values"""
    values = []
    for _ in range(length):
        r = rng.random()
        if r < 0.15 and values:
            v = -rng.choice(values)
            values.append(v if not math.isnan(v) else 1.0)
            continue
        if r < 0.18:
            values.append(rng.choice([math.inf, -math.inf, math.nan]))
            continue
        if r < 0.25:
            values.append(math.ldexp(rng.randrange(1, 1 << 52), -1074))
            continue
        e = rng.randrange(-1074, 1024)
        m = 1 + rng.random()
        v = math.ldexp(m, min(e, 1023) - 1) if e > -1022 else math.ldexp(rng.randrange(1, 1 << 20), -1074)
        values.append(v if rng.random() < 0.5 else -v)
    return values


def main():
    p = math.ldexp
    cases = [
        case("small value next to cancelling large values", [2.0, 1e20, -1e20, 4.0, 5.0], [1, 2, 3, 4]),
        case("2^150 2^75 cancellation", [p(1, 150), p(1, 75), 1.0, -p(1, 150), -p(1, 75), 1.0, 1.0, 1.0, 1.0, 1.0],
             [2, 5]),
        case("1e100 1e50 cancellation", [1e100, 1e50, 1.0, -1e50, -1e100, 1.0, 1.0, 1.0, 1.0, 1.0], [5]),
        case("cancellation within one window", [5.0, 1e300, -1e300, 7.0, 1e300, 3.0, -1e300], [2, 3, 4]),
        case("largest float repeated", [DMAX] * 6, [2, 3, 5, 6]),
        case("largest floats cancelling", [DMAX, DMAX, -DMAX, -DMAX, 1.0, DMAX], [2, 3, 4]),
        case("overflow and subnormal values", [1e308, 1e308, MIN_NORMAL, MIN_NORMAL, TINY, 1e308, TINY], [2, 3]),
        case("subnormal values", [TINY, TINY, -TINY, p(3, -1074), p((1 << 52) - 1, -1074), MIN_NORMAL], [1, 2, 3]),
        case("ties to even", [p(1, 53), 1.0, 3.0, -1.0, p(1, 53), 5.0], [2, 3]),
        case("negative ties", [-p(1, 53), -1.0, -3.0, 1.0, -p(1, 53), -5.0], [2, 3]),
        case("sticky bit above a tie", [p(1, 53), 1.0, TINY, 1.0, TINY], [3]),
        case("borrow across limbs", [1.0, -TINY, p(1, 64), -1.0, -p(1, 1000), TINY, p(1, 1000)], [2, 3]),
        case("decimal fractions", [0.1, 0.2, 0.3, 0.4, 0.7, -0.6], [2, 3, 6]),
        case("infinities and NaN", [1.0, math.inf, 2.0, -math.inf, 3.0, 4.0, math.nan, 5.0, 6.0, 7.0], [1, 2, 3]),
        case("signed zeros", [0.0, -0.0, -0.0, 1.0, -1.0], [1, 2, 3]),
    ]
    rng = random.Random(9458)
    for i in range(6):
        cases.append(case(f"random stream {i}", random_stream(rng, 120), [1, 2, 3, 7, 16]))
    json.dump({"generator": "gen-exact-window-means.py", "cases": cases}, sys.stdout, indent=0)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
