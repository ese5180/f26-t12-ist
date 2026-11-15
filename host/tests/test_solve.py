import math
import random

import pytest

from ist.solve import (Ekf, Link, PairStat, classical_mds, extents, fix_position, inverse,
                       jacobi_eig, max_dim, solve, solve_delays, solve_layout)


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


def test_one_dimension_per_anchor_up_to_three():
    assert [max_dim(n) for n in range(6)] == [0, 1, 2, 3, 3, 3]


def test_extents_show_a_line_and_a_plane():
    line = extents([(0, 0, 0), (2, 0, 0), (5, 0, 0)])
    assert line[0] > 1 and line[1] < 1e-9
    plane = extents([(0, 0, 0), (4, 0, 0), (4, 3, 0), (0, 3, 0)])
    assert plane[1] > 1 and plane[2] < 1e-9


# ---- antenna delays ----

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


# ---- layout ----

def p3(p):
    return tuple(p) + (0.0,) * (3 - len(p))


def links_for(pts, b=None, noise=0.0, rng=None, keys=None, skip=()):
    keys = keys or list(pts)
    out = []
    for i in keys:
        for j in keys:
            if str(i) < str(j) and (i, j) not in skip and (j, i) not in skip:
                d = math.dist(p3(pts[i]), p3(pts[j]))
                off = (b[i] + b[j]) if b else 0.0
                n = rng.gauss(0, noise) if rng else 0.0
                out.append(Link(i, j, i, j, d + off + n, 0.01 ** 2))
    return out


def worst(lay, pts):
    return max(math.dist(lay.pos[k], p3(p)) for k, p in pts.items())


def test_layout_1d_hub_and_one_anchor():
    pts = {1: (0.0,), 2: (3.5,)}
    lay = solve_layout(links_for(pts), [1, 2], {}, dim=1)
    assert lay.dim == 1 and lay.spare == 0 and lay.unknowns == 1
    assert worst(lay, pts) < 1e-6


def test_layout_1d_with_tags_on_the_line_and_a_bad_height_ignored():
    pts = {1: (0.0,), 2: (4.0,), 3: (1.0,), 4: (5.5,)}
    lay = solve_layout(links_for(pts), [1, 2], {2: 9.0}, dim=1)   # heights do not apply in 1D
    assert lay.spare == 3            # 6 links, 3 unknowns
    assert worst(lay, pts) < 1e-4


def test_layout_2d_hub_and_two_anchors():
    pts = {1: (0.0, 0.0), 2: (3.0, 0.0), 3: (1.0, 2.0)}
    lay = solve_layout(links_for(pts), [1, 2, 3], {}, dim=2)
    assert lay.spare == 0 and lay.unknowns == 3
    assert worst(lay, pts) < 1e-3


def test_layout_2d_with_a_tag_as_an_extra_node():
    pts = {1: (0.0, 0.0), 2: (3.0, 0.0), 3: (1.0, 2.0)}
    lay = solve_layout(links_for(pts), [1, 2], {})
    assert lay.spare == 0
    for k, p in pts.items():
        assert math.dist(lay.pos[k][:2], p) < 1e-3


def test_layout_2d_mirror_convention():
    pts = {1: (0.0, 0.0), 2: (3.0, 0.0), 3: (1.0, -2.0), 4: (2.0, 1.0)}
    lay = solve_layout(links_for(pts), [1, 2, 3], {}, side=1)
    assert lay.pos[3][1] > 0            # order[2] forced to +y
    lay = solve_layout(links_for(pts), [1, 2, 3], {}, side=-1)
    assert math.dist(lay.pos[4][:2], pts[4]) < 1e-3


def test_layout_2d_noisy_with_outlier():
    rng = random.Random(7)
    pts = {i: p for i, p in enumerate([(0, 0), (5, 0), (5, 4), (0, 4), (2, 2), (3, 1)], 1)}
    links = links_for(pts, noise=0.01, rng=rng)
    links[3].mean += 0.6                 # one multipath link
    lay = solve_layout(links, [1, 2, 4], {})
    err = max(math.dist(lay.pos[k][:2], p) for k, p in pts.items())
    assert err < 0.05


def test_layout_3d_hub_and_three_anchors():
    pts = {1: (0, 0, 0), 2: (4, 0, 0), 3: (4, 3, 0), 4: (0.5, 3, 1.2)}
    lay = solve_layout(links_for(pts), [1, 2, 3, 4], {}, dim=3)
    assert lay.dim == 3 and lay.spare == 0 and lay.unknowns == 6
    assert worst(lay, pts) < 1e-3


def test_layout_3d_tags_only_ranged_to_the_fixed_boards():
    # Field mode has no tag-to-tag ranges; tags above and below the plane.
    pts = {1: (0, 0, 0), 2: (4, 0, 0), 3: (4, 3, 0), 4: (0.5, 3, 1.2),
           5: (1.5, 2.0, 0.3), 6: (2.5, 1.0, -0.6), 7: (3.0, 2.5, 0.9)}
    skip = [(5, 6), (5, 7), (6, 7)]
    lay = solve_layout(links_for(pts, skip=skip), [1, 2, 3, 4], {}, dim=3)
    assert lay.spare == 3
    assert worst(lay, pts) < 1e-3


def test_layout_3d_mirror_conventions():
    pts = {1: (0, 0, 0), 2: (4, 0, 0), 3: (4, 3, 0), 4: (0.5, 3, -1.2), 5: (1.5, 2.0, 0.3)}
    lay = solve_layout(links_for(pts), [1, 2, 3, 4], {}, dim=3, up=1)
    assert lay.pos[4][2] > 0             # third anchor forced above
    assert abs(lay.pos[5][2] + 0.3) < 1e-3
    lay = solve_layout(links_for(pts), [1, 2, 3, 4], {}, dim=3, up=-1)
    assert worst(lay, pts) < 1e-3


def test_layout_3d_with_measured_heights_is_level():
    # Anchors at different heights: with heights given the frame is the floor's.
    pts = {1: (0, 0, 2.0), 2: (5, 0, 2.6), 3: (5, 4, 1.8), 4: (0, 4, 3.0), 5: (2.0, 1.5, 0.4)}
    heights = {k: pts[k][2] for k in (1, 2, 3, 4)}
    lay = solve_layout(links_for(pts), [1, 2, 3, 4], heights, dim=3, z_hint={5: 0.0})
    assert lay.unknowns == 5 + 3 and lay.spare == 2
    assert worst(lay, pts) < 1e-3


def test_layout_warns_about_boards_in_one_plane():
    pts = {1: (0, 0, 0), 2: (4, 0, 0), 3: (4, 3, 0), 4: (0, 3, 0.02)}
    lay = solve_layout(links_for(pts), [1, 2, 3, 4], {}, dim=3)
    assert any("in one plane" in n and "--dim 2" in n for n in lay.notes)
    flat = solve_layout(links_for(pts), [1, 2, 3, 4], {}, dim=2)
    assert not flat.notes and flat.spare == 1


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


# ---- tag position ----

def ranges_to(p, anchors):
    return [math.dist(p, a) for a in anchors]


def test_fix_needs_one_more_board_than_dimensions():
    a = [(0, 0, 0), (4, 0, 0), (4, 3, 0), (0, 3, 1)]
    p = (1.0, 1.0, 0.2)
    for dim in (1, 2, 3):
        assert fix_position(a[:dim], ranges_to(p, a[:dim]), dim) is None
        assert fix_position(a[:dim + 1], ranges_to(p, a[:dim + 1]), dim) is not None


def test_fix_1d_is_the_foot_of_the_perpendicular():
    anchors = [(0.0, 0.0, 0.0), (4.0, 0.0, 0.0)]
    for p in [(1.0, 0.0, 0.0), (1.0, 0.7, 0.3), (3.2, -1.5, 0.0), (5.0, 0.4, 0.0),
              (-0.8, 0.0, 0.6)]:
        fx = fix_position(anchors, ranges_to(p, anchors), 1)
        assert abs(fx.pos[0] - p[0]) < 1e-9 and fx.pos[1:] == (0.0, 0.0)
        assert abs(fx.off - math.hypot(p[1], p[2])) < 1e-6


def test_fix_1d_flags_ranges_too_short_to_reach():
    anchors = [(0.0, 0.0, 0.0), (4.0, 0.0, 0.0)]
    fx = fix_position(anchors, [1.5, 2.0], 1)      # 3.5 m of range for a 4 m gap
    assert fx.off < 0


def test_fix_2d_three_boards_and_heights():
    anchors = [(0, 0, 2.5), (6, 0, 2.5), (6, 5, 1.0)]
    p = (2.2, 3.1, 1.2)
    fx = fix_position(anchors, ranges_to(p, anchors), 2, z=1.2)
    assert math.dist(fx.pos, p) < 1e-4 and fx.rms < 1e-4
    anchors.append((0, 5, 1.0))
    fx = fix_position(anchors, ranges_to(p, anchors), 2, z=1.2)
    assert math.dist(fx.pos, p) < 1e-4 and fx.n == 4


def test_fix_3d_four_boards():
    anchors = [(0, 0, 0), (4, 0, 0), (4, 3, 0), (0.5, 3, 1.2)]
    for p in [(1.5, 2.0, 0.3), (2.5, 1.0, -0.8), (3.5, 0.5, 2.0)]:
        fx = fix_position(anchors, ranges_to(p, anchors), 3)
        assert math.dist(fx.pos, p) < 1e-4, p


def test_fix_3d_boards_in_one_plane_uses_the_height_hint_then_the_last_fix():
    anchors = [(0, 0, 2.5), (6, 0, 2.5), (6, 5, 2.5), (0, 5, 2.5)]
    p = (2.0, 3.0, 1.0)                  # its mirror image is at z = 4.0
    r = ranges_to(p, anchors)
    assert abs(fix_position(anchors, r, 3, z=0.0).pos[2] - 1.0) < 1e-3
    assert abs(fix_position(anchors, r, 3, z=5.0).pos[2] - 4.0) < 1e-3
    assert abs(fix_position(anchors, r, 3, z=5.0, prev=(2.0, 3.0, 1.2)).pos[2] - 1.0) < 1e-3


def test_fix_tolerates_one_long_range_with_a_spare_board():
    anchors = [(0, 0, 0), (6, 0, 0), (6, 5, 0), (0, 5, 0), (3, 6, 0)]
    p = (2.0, 2.0, 0.0)
    r = ranges_to(p, anchors)
    r[2] += 1.0                          # blocked path reads long
    fx = fix_position(anchors, r, 2)
    assert math.dist(fx.pos, p) < 0.25


@pytest.mark.parametrize("dim", [2, 3])
def test_ekf_follows_and_rejects_blocked_range(dim):
    anchors = [(0, 0, 0), (6, 0, 0), (6, 5, 0), (0, 5, 2.0), (3, 2, 3.0)]
    k = Ekf((1.0, 1.0, 0.5), dim)
    rng = random.Random(5)
    rejected = 0
    for step in range(100):
        t = step * 0.1
        p = (1.0 + 0.3 * t, 1.0 + 0.2 * t, 0.5)
        k.predict(0.1)
        for i, a in enumerate(anchors):
            r = math.dist(p, a) + rng.gauss(0, 0.05)
            if step == 60 and i == 2:
                r += 1.5          # blocked path reads long
                rejected += not k.update(a, r, z_tag=0.5)
            else:
                k.update(a, r, z_tag=0.5)
    assert rejected == 1
    assert math.dist(k.position(0.5), p) < 0.15


def test_ekf_1d_takes_the_line_fix():
    anchors = [(0.0, 0.0, 0.0), (5.0, 0.0, 0.0)]
    k = Ekf((1.0,), 1)
    rng = random.Random(9)
    for step in range(80):
        x = 1.0 + 0.04 * step
        p = (x, 0.4, 0.0)                # 40 cm beside the line
        k.predict(0.1)
        r = [math.dist(p, a) + rng.gauss(0, 0.03) for a in anchors]
        fx = fix_position(anchors, r, 1)
        k.update_axis(0, fx.pos[0], fx.gain * 0.03 ** 2)
    assert abs(k.position()[0] - x) < 0.08 and k.position()[1:] == (0.0, 0.0)
    assert abs(k.s[1] - 0.4) < 0.15      # the velocity state
