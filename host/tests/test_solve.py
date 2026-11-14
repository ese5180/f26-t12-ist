import math
import random

import pytest

from ist.solve import (Ekf2D, Link, PairStat, classical_mds, fix_2d, inverse, jacobi_eig,
                       solve, solve_delays, solve_layout)


def test_linear_algebra():
    a = [[4.0, 1.0, 0.0], [1.0, 3.0, 1.0], [0.0, 1.0, 2.0]]
    x = solve(a, [1.0, 2.0, 3.0])
    assert all(abs(sum(a[i][j] * x[j] for j in range(3)) - b) < 1e-12
               for i, b in enumerate([1.0, 2.0, 3.0]))
    inv = inverse(a)
    for i in range(3):
        for j in range(3):
            assert abs(sum(a[i][k] * inv[k][j] for k in range(3)) - (i == j)) < 1e-12
    vals, _ = jacobi_eig(a)
    assert abs(sum(vals) - 9.0) < 1e-9
    with pytest.raises(ValueError):
        solve([[1.0, 2.0], [2.0, 4.0]], [1.0, 2.0])


def test_mds_recovers_distances():
    pts = [(0, 0), (4, 0), (4, 3), (0, 3), (2, 1.5)]
    d = [[math.dist(p, q) for q in pts] for p in pts]
    xy = classical_mds(d)
    for i in range(5):
        for j in range(5):
            assert abs(math.dist(xy[i], xy[j]) - d[i][j]) < 1e-6


def stat(mean, std=0.02, n=200):
    return PairStat(n, mean, std, 2.0)


def test_delays_three_boards_exact():
    b = {1: 0.06, 2: -0.03, 3: 0.11}
    true = {(1, 2): 3.0, (1, 3): 2.0, (2, 3): 2.5}
    stats = {p: stat(d + b[p[0]] + b[p[1]]) for p, d in true.items()}
    res = solve_delays(stats, true, {a: (0.0, 0.3) for a in b})
    assert res.spare == 0
    for a in b:
        assert abs(res.b[a] - b[a]) < 0.01


def test_delays_with_too_few_distances_use_prior():
    prior = {1: (0.05, 0.05), 2: (0.02, 0.05), 3: (-0.01, 0.05)}
    stats = {(1, 2): stat(3.0 + 0.07)}
    res = solve_delays(stats, {(1, 2): 3.0}, prior)
    assert res.spare == -2
    assert abs(res.b[3] - (-0.01)) < 1e-9          # untouched board keeps its prior
    assert abs(res.b[1] + res.b[2] - 0.07) < 0.01   # the measured pair is honoured


def test_delays_drop_bad_link_with_many_boards():
    rng = random.Random(3)
    pts = {i: (rng.uniform(0, 5), rng.uniform(0, 5)) for i in range(1, 7)}
    b = {i: rng.uniform(-0.08, 0.08) for i in pts}
    known, stats = {}, {}
    for i in pts:
        for j in pts:
            if i < j:
                d = math.dist(pts[i], pts[j])
                known[(i, j)] = d
                stats[(i, j)] = stat(d + b[i] + b[j] + rng.gauss(0, 0.003))
    stats[(2, 5)] = stat(stats[(2, 5)].mean + 0.40)   # blocked path
    res = solve_delays(stats, known, {a: (0.0, 0.3) for a in pts})
    assert (2, 5) in res.dropped
    assert max(abs(res.b[a] - b[a]) for a in pts) < 0.015


def links_for(pts, b=None, noise=0.0, rng=None, keys=None):
    keys = keys or list(pts)
    out = []
    for i in keys:
        for j in keys:
            if str(i) < str(j):
                d = math.dist(pts[i], pts[j])
                off = (b[i] + b[j]) if b else 0.0
                n = rng.gauss(0, noise) if rng else 0.0
                out.append(Link(i, j, i, j, d + off + n, 0.01 ** 2))
    return out


def test_layout_minimal_hub_anchor_tag():
    pts = {1: (0.0, 0.0), 2: (3.0, 0.0), 3: (1.0, 2.0)}
    lay = solve_layout(links_for(pts), [1, 2], {})
    assert lay.spare == 0
    for k, p in pts.items():
        assert math.dist(lay.pos[k][:2], p) < 1e-3


def test_layout_mirror_convention():
    pts = {1: (0.0, 0.0), 2: (3.0, 0.0), 3: (1.0, -2.0), 4: (2.0, 1.0)}
    lay = solve_layout(links_for(pts), [1, 2, 3], {}, side=1)
    assert lay.pos[3][1] > 0            # order[2] forced to +y
    lay = solve_layout(links_for(pts), [1, 2, 3], {}, side=-1)
    assert math.dist(lay.pos[4][:2], pts[4]) < 1e-3


def test_layout_noisy_with_outlier():
    rng = random.Random(7)
    pts = {i: p for i, p in enumerate([(0, 0), (5, 0), (5, 4), (0, 4), (2, 2), (3, 1)], 1)}
    links = links_for(pts, noise=0.01, rng=rng)
    links[3].mean += 0.6                 # one multipath link
    lay = solve_layout(links, [1, 2, 4], {})
    err = max(math.dist(lay.pos[k][:2], p) for k, p in pts.items())
    assert err < 0.05


def test_self_calibration_seven_boards():
    rng = random.Random(11)
    pts = {i: (rng.uniform(0, 6), rng.uniform(0, 6)) for i in range(1, 8)}
    pts[1], pts[2] = (0.0, 0.0), (5.0, 0.0)
    b = {i: rng.uniform(-0.06, 0.06) for i in pts}
    prior = {i: (b[i] + rng.gauss(0, 0.02), 0.05) for i in pts}
    links = links_for(pts, b, noise=0.003, rng=rng)
    lay = solve_layout(links, [1, 2], {}, estimate_delays=True, prior=prior)
    assert lay.spare >= 0
    assert max(abs(lay.b[i] - b[i]) for i in pts) < 0.04


def test_self_calibration_three_boards_warns():
    pts = {1: (0.0, 0.0), 2: (3.0, 0.0), 3: (1.0, 2.0)}
    lay = solve_layout(links_for(pts), [1, 2], {}, estimate_delays=True,
                       prior={i: (0.0, 0.05) for i in pts})
    assert lay.spare < 0 and lay.notes


def test_fix_two_anchors_and_side():
    anchors = [(0.0, 0.0, 0.0), (4.0, 0.0, 0.0)]
    p = (1.5, 2.0)
    r = [math.dist(p, a[:2]) for a in anchors]
    x, y, _ = fix_2d(anchors, r, side=1)
    assert math.dist((x, y), p) < 1e-6
    x, y, _ = fix_2d(anchors, r, side=-1)
    assert math.dist((x, y), (1.5, -2.0)) < 1e-6


def test_fix_with_heights_and_four_anchors():
    anchors = [(0, 0, 2.5), (6, 0, 2.5), (6, 5, 1.0), (0, 5, 1.0)]
    p = (2.2, 3.1, 1.2)
    r = [math.dist(p, a) for a in anchors]
    x, y, rms = fix_2d(anchors, r, z_tag=1.2)
    assert math.dist((x, y), p[:2]) < 1e-4 and rms < 1e-4


def test_ekf_follows_and_rejects_blocked_range():
    anchors = [(0, 0, 0), (6, 0, 0), (6, 5, 0), (0, 5, 0)]
    k = Ekf2D(1.0, 1.0)
    rng = random.Random(5)
    for step in range(100):
        t = step * 0.1
        p = (1.0 + 0.3 * t, 1.0 + 0.2 * t)
        k.predict(0.1)
        for i, a in enumerate(anchors):
            r = math.dist(p, a[:2]) + rng.gauss(0, 0.05)
            if step == 60 and i == 2:
                r += 1.5          # blocked path reads long
            k.update(a, r)
    assert math.dist((k.s[0], k.s[1]), p) < 0.15
