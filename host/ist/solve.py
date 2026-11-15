"""Calibration and positioning math, in plain Python (no numpy needed).

Problem sizes are tiny (at most a few dozen boards), so small dense solvers
are plenty. All lengths are metres.

Range model (docs/uwb-calibration-algorithms.md section 6.1):

    measured_ij = |p_i - p_j| + b_i + b_j + noise

b_i is board i's range offset from a wrong antenna delay. With the delay d_i
programmed for both TX and RX, the board's corrected delay is
d_i + b_i / M_PER_DTU (protocol.M_PER_DTU = 4.69 mm per unit).

Everything that involves positions works in 1, 2 or 3 dimensions. The hub
and its anchors are the fixed boards; n anchors (n + 1 fixed boards) carry
min(n, 3) dimensions: one anchor a line, two a plane, three space.
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field
from typing import Dict, Hashable, Iterable, List, Optional, Sequence, Tuple

from .protocol import M_PER_DTU, Range

Pair = Tuple[int, int]


# --------------------------------------------------------------------------
# Small dense linear algebra
# --------------------------------------------------------------------------

def solve(a: List[List[float]], b: List[float]) -> List[float]:
    """Solve a x = b by Gaussian elimination with partial pivoting."""
    n = len(b)
    m = [row[:] + [b[i]] for i, row in enumerate(a)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(m[r][c]))
        if abs(m[p][c]) < 1e-12:
            raise ValueError("singular system")
        m[c], m[p] = m[p], m[c]
        for r in range(c + 1, n):
            f = m[r][c] / m[c][c]
            if f:
                for k in range(c, n + 1):
                    m[r][k] -= f * m[c][k]
    x = [0.0] * n
    for r in range(n - 1, -1, -1):
        x[r] = (m[r][n] - sum(m[r][k] * x[k] for k in range(r + 1, n))) / m[r][r]
    return x


def inverse(a: List[List[float]]) -> List[List[float]]:
    n = len(a)
    cols = [solve(a, [1.0 if i == j else 0.0 for i in range(n)]) for j in range(n)]
    return [[cols[j][i] for j in range(n)] for i in range(n)]


def jacobi_eig(s: List[List[float]], sweeps: int = 60) -> Tuple[List[float], List[List[float]]]:
    """Eigen-decomposition of a symmetric matrix: (values, vectors as columns)."""
    n = len(s)
    a = [row[:] for row in s]
    v = [[1.0 if i == j else 0.0 for j in range(n)] for i in range(n)]
    for _ in range(sweeps):
        off = sum(a[i][j] ** 2 for i in range(n) for j in range(n) if i != j)
        if off < 1e-20:
            break
        for p in range(n):
            for q in range(p + 1, n):
                if abs(a[p][q]) < 1e-15:
                    continue
                theta = (a[q][q] - a[p][p]) / (2 * a[p][q])
                t = (1 if theta >= 0 else -1) / (abs(theta) + math.sqrt(theta * theta + 1))
                c = 1 / math.sqrt(t * t + 1)
                sn = t * c
                for k in range(n):
                    akp, akq = a[k][p], a[k][q]
                    a[k][p], a[k][q] = c * akp - sn * akq, sn * akp + c * akq
                for k in range(n):
                    apk, aqk = a[p][k], a[q][k]
                    a[p][k], a[q][k] = c * apk - sn * aqk, sn * apk + c * aqk
                for k in range(n):
                    vkp, vkq = v[k][p], v[k][q]
                    v[k][p], v[k][q] = c * vkp - sn * vkq, sn * vkp + c * vkq
    return [a[i][i] for i in range(n)], v


# --------------------------------------------------------------------------
# Pair statistics
# --------------------------------------------------------------------------

@dataclass
class PairStat:
    n: int
    mean: float      # metres, after outlier trimming
    std: float       # metres
    nlos_db: float   # median receive minus first-path power
    dropped: int = 0

    @property
    def var_mean(self) -> float:
        """Variance of the mean, with a 5 mm floor for unmodelled bias."""
        s = self.std if self.std == self.std else 0.05
        return s * s / max(self.n, 1) + 0.005 ** 2


def _median(xs: Sequence[float]) -> float:
    s = sorted(xs)
    n = len(s)
    return s[n // 2] if n % 2 else 0.5 * (s[n // 2 - 1] + s[n // 2])


def pair_stats(ranges: Iterable[Range], min_samples: int = 3) -> Dict[Pair, PairStat]:
    """Per-pair mean and spread, both directions pooled, with samples more
    than 4 robust deviations from the median dropped (multipath spikes).
    """
    by_pair: Dict[Pair, List[Range]] = {}
    for r in ranges:
        by_pair.setdefault(r.pair, []).append(r)
    out: Dict[Pair, PairStat] = {}
    for pair, rs in by_pair.items():
        xs = [r.m for r in rs]
        if len(xs) < min_samples:
            continue
        med = _median(xs)
        mad = _median([abs(x - med) for x in xs]) * 1.4826 or 0.01
        keep = [x for x in xs if abs(x - med) <= 4 * mad]
        n = len(keep)
        mean = sum(keep) / n
        std = math.sqrt(sum((x - mean) ** 2 for x in keep) / (n - 1)) if n > 1 else float("nan")
        out[pair] = PairStat(n, mean, std, _median([r.diag.nlos_db() for r in rs]),
                             len(xs) - n)
    return out


# --------------------------------------------------------------------------
# Antenna delays from tape-measured distances
# --------------------------------------------------------------------------

@dataclass
class DelayResult:
    b: Dict[int, float]                  # range offset per board (m)
    sigma: Dict[int, float]              # its standard deviation (m)
    residual: Dict[Pair, float]          # measured - true - b_i - b_j (m)
    used: List[Pair]
    dropped: Dict[Pair, str]
    spare: int                           # equations minus unknowns (prior not counted)

    def new_delay(self, addr: int, current: int) -> int:
        return int(round(current + self.b[addr] / M_PER_DTU))


def solve_delays(stats: Dict[Pair, PairStat], known: Dict[Pair, float],
                 prior: Dict[int, Tuple[float, float]], tape_sigma: float = 0.01,
                 max_std: float = 0.10, gate: float = 3.0) -> DelayResult:
    """Weighted least squares for b over every board in `prior`.

    Each pair with a known distance gives  mean_ij - D_ij = b_i + b_j.
    prior[addr] = (mean, sigma) keeps the problem solvable with any number
    of boards or distances (the factory OTP value, or a weak zero prior);
    with three boards and all three distances the data dominate it. Noisy
    links (std > max_std, multipath) and links whose residual exceeds
    `gate` sigmas are dropped while enough equations remain.
    """
    boards = sorted(prior)
    idx = {a: i for i, a in enumerate(boards)}
    rows = [p for p in known if p in stats and p[0] in idx and p[1] in idx]
    dropped: Dict[Pair, str] = {}
    noisy = [p for p in rows if stats[p].std == stats[p].std and stats[p].std > max_std]
    for p in noisy:
        if len(rows) - 1 >= len(boards):
            rows.remove(p)
            dropped[p] = f"spread {stats[p].std * 100:.1f} cm (multipath?)"
    for p in known:
        if p not in stats:
            dropped[p] = "no measurements"

    while True:
        n = len(boards)
        nm = [[0.0] * n for _ in range(n)]
        rhs = [0.0] * n
        for a, (mu, sg) in prior.items():
            i = idx[a]
            nm[i][i] += 1 / sg ** 2
            rhs[i] += mu / sg ** 2
        var = {}
        for p in rows:
            i, j = idx[p[0]], idx[p[1]]
            var[p] = stats[p].var_mean + tape_sigma ** 2
            w = 1 / var[p]
            e = stats[p].mean - known[p]
            for u in (i, j):
                rhs[u] += w * e
                for v in (i, j):
                    nm[u][v] += w
        x = solve(nm, rhs)
        cov = inverse(nm)
        res = {p: stats[p].mean - known[p] - x[idx[p[0]]] - x[idx[p[1]]] for p in rows}
        worst = max(rows, key=lambda p: abs(res[p]) / math.sqrt(var[p]), default=None)
        if (worst is not None and abs(res[worst]) / math.sqrt(var[worst]) > gate
                and len(rows) - 1 >= len(boards)):
            rows.remove(worst)
            dropped[worst] = f"residual {res[worst] * 100:+.1f} cm"
            continue
        return DelayResult({a: x[idx[a]] for a in boards},
                           {a: math.sqrt(cov[idx[a]][idx[a]]) for a in boards},
                           res, rows, dropped, len(rows) - len(boards))


# --------------------------------------------------------------------------
# Geometry helpers
# --------------------------------------------------------------------------

Vec = Tuple[float, float, float]


def _sub(a: Sequence[float], b: Sequence[float]) -> List[float]:
    return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]


def _dot(a: Sequence[float], b: Sequence[float]) -> float:
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _norm(a: Sequence[float]) -> float:
    return math.sqrt(_dot(a, a))


def _cross(a: Sequence[float], b: Sequence[float]) -> List[float]:
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def extents(points: Sequence[Sequence[float]]) -> List[float]:
    """RMS spread of the points along their three principal axes, largest
    first. The second is near zero for points on a line, the third for points
    in a plane: that is what limits a 2D or 3D solve.
    """
    n = len(points)
    if n == 0:
        return [0.0, 0.0, 0.0]
    c = [sum(p[i] for p in points) / n for i in range(3)]
    cov = [[sum((p[i] - c[i]) * (p[j] - c[j]) for p in points) / n for j in range(3)]
           for i in range(3)]
    vals, _ = jacobi_eig(cov)
    return [math.sqrt(max(v, 0.0)) for v in sorted(vals, reverse=True)]


def max_dim(n_anchors: int) -> int:
    """Dimensions that the hub plus n anchors can calibrate and track: one
    per anchor, up to three.
    """
    return max(0, min(n_anchors, 3))


# --------------------------------------------------------------------------
# Tag position from ranges to boards at known positions
# --------------------------------------------------------------------------

@dataclass
class Fix:
    pos: Vec
    rms: float           # rms range residual (m)
    n: int               # ranges used
    off: float = 0.0     # 1D only: distance from the line; negative when the
    #                      ranges are too short to reach it (range bias)
    gain: float = 1.0    # 1D only: variance of x per unit of range variance


def _fix_1d(anchors: Sequence[Vec], ranges: Sequence[float]) -> Optional[Fix]:
    """Position along the x axis: the foot of the perpendicular from the tag.

    r_i^2 - r_j^2 is linear in x and the tag's distance from the line drops
    out, so the result is exact wherever the tag is, not only on the line.
    """
    x0, r0 = anchors[0][0], ranges[0]
    num = den = gain = 0.0
    for a, r in zip(anchors[1:], ranges[1:]):
        g = 2.0 * (a[0] - x0)
        num += g * (r0 * r0 - r * r + a[0] * a[0] - x0 * x0)
        den += g * g
        gain += g * g * 4.0 * (r0 * r0 + r * r)
    if den < 1e-9:
        return None
    x = num / den
    gain /= den * den
    h2 = sum(r * r - (x - a[0]) ** 2 for a, r in zip(anchors, ranges)) / len(ranges)
    off = math.sqrt(h2) if h2 >= 0 else -math.sqrt(-h2)
    hh = max(h2, 0.0)
    rms = math.sqrt(sum((math.sqrt((x - a[0]) ** 2 + hh) - r) ** 2
                        for a, r in zip(anchors, ranges)) / len(ranges))
    return Fix((x, 0.0, 0.0), rms, len(ranges), off, gain)


def _gauss_newton(anchors: Sequence[Vec], ranges: Sequence[float], start: Sequence[float],
                  free: Sequence[int]) -> Tuple[List[float], float]:
    """Huber-weighted Gauss-Newton over the `free` axes of the position;
    returns (position, rms residual).
    """
    p = list(start)
    m = len(free)
    for _ in range(25):
        jtj = [[0.0] * m for _ in range(m)]
        jtr = [0.0] * m
        for a, rk in zip(anchors, ranges):
            d = _sub(p, a)
            dist = _norm(d) or 1e-9
            r = dist - rk
            w = 1.0 if abs(r) < 0.15 else 0.15 / abs(r)
            g = [d[ax] / dist for ax in free]
            for i in range(m):
                jtr[i] += w * g[i] * r
                for j in range(m):
                    jtj[i][j] += w * g[i] * g[j]
        for i in range(m):
            jtj[i][i] += 1e-9
        try:
            step = solve(jtj, [-v for v in jtr])
        except ValueError:
            break
        # A step is never longer than 5 m: keeps a poor start from flying off.
        scale = min(1.0, 5.0 / (math.sqrt(sum(v * v for v in step)) or 1e-9))
        for i, ax in enumerate(free):
            p[ax] += scale * step[i]
        if sum(abs(v) for v in step) < 1e-6:
            break
    rms = math.sqrt(sum((_norm(_sub(p, a)) - rk) ** 2 for a, rk in zip(anchors, ranges))
                    / len(ranges))
    return p, rms


def _linear_start(anchors: Sequence[Vec], ranges: Sequence[float], free: Sequence[int],
                  fixed: Sequence[float]) -> Optional[List[float]]:
    """Closed-form start: subtract the first range equation from the others."""
    a0, r0 = anchors[0], ranges[0]
    m = len(free)
    rows, rhs = [], []
    for a, r in zip(anchors[1:], ranges[1:]):
        rows.append([2.0 * (a[ax] - a0[ax]) for ax in free])
        k = r0 * r0 - r * r + _dot(a, a) - _dot(a0, a0)
        # Known coordinates move to the right-hand side.
        k -= sum(2.0 * (a[ax] - a0[ax]) * fixed[ax] for ax in range(3) if ax not in free)
        rhs.append(k)
    ata = [[sum(r[i] * r[j] for r in rows) for j in range(m)] for i in range(m)]
    atb = [sum(r[i] * b for r, b in zip(rows, rhs)) for i in range(m)]
    scale = max(max(abs(v) for v in row) for row in ata) or 1.0
    try:
        # Reject a nearly singular system (boards on a line or in a plane).
        if min(jacobi_eig(ata)[0]) < 1e-4 * scale:
            return None
        sol = solve(ata, atb)
    except ValueError:
        return None
    p = list(fixed)
    for i, ax in enumerate(free):
        p[ax] = sol[i]
    return p


def fix_position(anchors: Sequence[Vec], ranges: Sequence[float], dim: int, z: float = 0.0,
                 prev: Optional[Sequence[float]] = None) -> Optional[Fix]:
    """Position of a tag from its ranges to boards at known positions.

    dim 1: at least 2 boards; the position along the x axis (see _fix_1d).
    dim 2: at least 3 boards; (x, y) with the tag at height z.
    dim 3: at least 4 boards; (x, y, z). If the boards lie in one plane the
           two mirror-image solutions fit equally well: the one nearer the
           previous fix, or else nearer height z, is returned.
    Returns None with too few ranges.
    """
    anchors = [tuple(a) for a in anchors]
    if dim not in (1, 2, 3) or len(anchors) != len(ranges) or len(anchors) < dim + 1:
        return None
    if dim == 1:
        return _fix_1d(anchors, ranges)
    free = (0, 1) if dim == 2 else (0, 1, 2)
    c = [sum(a[i] for a in anchors) / len(anchors) for i in range(3)]
    starts: List[List[float]] = []
    if prev is not None:
        starts.append([prev[0], prev[1], prev[2] if dim == 3 else z])
    else:
        lin = _linear_start(anchors, ranges, free, [0.0, 0.0, z])
        if lin is not None:
            starts.append(lin)
        if dim == 2:
            starts.append([c[0], c[1], z])
        else:
            # Either side of the boards' plane (or of their centre).
            nrm = [0.0, 0.0, 1.0]
            if len(anchors) >= 3:
                cr = _cross(_sub(anchors[1], anchors[0]), _sub(anchors[2], anchors[0]))
                if _norm(cr) > 1e-6:
                    nrm = [v / _norm(cr) for v in cr]
            starts.append([c[i] + nrm[i] for i in range(3)])
            starts.append([c[i] - nrm[i] for i in range(3)])
    best: Optional[Tuple[List[float], float]] = None
    for st in starts:
        p, rms = _gauss_newton(anchors, ranges, st, free)
        if dim == 2:
            p[2] = z
        if best is None or rms < best[1] - 0.005 or \
                (abs(rms - best[1]) <= 0.005 and abs(p[2] - z) < abs(best[0][2] - z) - 1e-6):
            best = (p, rms)
    if best is None:
        return None
    return Fix((best[0][0], best[0][1], best[0][2]), best[1], len(ranges))


class Ekf:
    """Constant-velocity Kalman filter in 1, 2 or 3 dimensions.

    In 2D and 3D it takes ranges one at a time and gates each against its
    prediction, so a blocked path (which reads long) is rejected and the
    filter keeps going on the ranges that remain. In 1D it takes the
    along-the-line fix as a direct measurement (update_axis).
    """

    def __init__(self, pos: Sequence[float], dim: int, accel: float = 2.0,
                 sigma: float = 0.10) -> None:
        self.dim = dim
        n = 2 * dim
        self.s = [float(v) for v in pos[:dim]] + [0.0] * dim
        self.p = [[0.0] * n for _ in range(n)]
        for i in range(dim):
            self.p[i][i] = 0.25
            self.p[dim + i][dim + i] = 1.0
        self.accel = accel
        self.sigma = sigma
        self.rejected = 0

    def position(self, z: float = 0.0) -> Vec:
        """(x, y, z); axes the filter does not estimate are 0 (y) or z."""
        d = self.dim
        return (self.s[0], self.s[1] if d >= 2 else 0.0, self.s[2] if d == 3 else z)

    def predict(self, dt: float) -> None:
        dt = max(dt, 0.0)
        d, n = self.dim, 2 * self.dim
        f = [[1.0 if i == j else 0.0 for j in range(n)] for i in range(n)]
        for i in range(d):
            f[i][d + i] = dt
        self.s = [sum(f[i][k] * self.s[k] for k in range(n)) for i in range(n)]
        fp = [[sum(f[i][k] * self.p[k][j] for k in range(n)) for j in range(n)] for i in range(n)]
        self.p = [[sum(fp[i][k] * f[j][k] for k in range(n)) for j in range(n)] for i in range(n)]
        q = self.accel ** 2
        for i in range(d):
            self.p[i][i] += q * dt ** 4 / 4
            self.p[i][d + i] += q * dt ** 3 / 2
            self.p[d + i][i] += q * dt ** 3 / 2
            self.p[d + i][d + i] += q * dt * dt

    def _scalar_update(self, h: List[float], innov: float, var: float, gate: float) -> bool:
        n = 2 * self.dim
        ph = [sum(self.p[i][k] * h[k] for k in range(n)) for i in range(n)]
        s = sum(h[i] * ph[i] for i in range(n)) + var
        if innov * innov / s > gate:
            self.rejected += 1
            return False
        self.rejected = 0
        k = [v / s for v in ph]
        self.s = [self.s[i] + k[i] * innov for i in range(n)]
        self.p = [[self.p[i][j] - k[i] * ph[j] for j in range(n)] for i in range(n)]
        return True

    def update(self, anchor: Sequence[float], rng: float, z_tag: float = 0.0,
               gate: float = 9.0) -> bool:
        """One range to a board at a known position; False if gated out."""
        d = _sub(self.position(z_tag), anchor)
        pred = _norm(d) or 1e-9
        h = [d[i] / pred for i in range(self.dim)] + [0.0] * self.dim
        return self._scalar_update(h, rng - pred, self.sigma ** 2, gate)

    def update_axis(self, axis: int, value: float, var: float, gate: float = 9.0) -> bool:
        """A direct measurement of one coordinate; False if gated out."""
        h = [0.0] * (2 * self.dim)
        h[axis] = 1.0
        return self._scalar_update(h, value - self.s[axis], var, gate)


# --------------------------------------------------------------------------
# Layout (and optional delay self-calibration) from ranges alone
# --------------------------------------------------------------------------

def classical_mds(d: List[List[float]], dim: int = 2) -> List[List[float]]:
    """Coordinates whose distances best match d (Torgerson MDS)."""
    n = len(d)
    sq = [[d[i][j] ** 2 for j in range(n)] for i in range(n)]
    rm = [sum(r) / n for r in sq]
    gm = sum(rm) / n
    bm = [[-0.5 * (sq[i][j] - rm[i] - rm[j] + gm) for j in range(n)] for i in range(n)]
    vals, vecs = jacobi_eig(bm)
    order = sorted(range(n), key=lambda k: -vals[k])[:dim]
    return [[vecs[i][k] * math.sqrt(max(vals[k], 0.0)) for k in order] for i in range(n)]


@dataclass
class Link:
    a: Hashable          # node keys
    b: Hashable
    ba: int              # board addresses (for delay offsets)
    bb: int
    mean: float
    var: float


@dataclass
class LayoutResult:
    pos: Dict[Hashable, Vec]
    b: Dict[int, float]
    sigma_b: Dict[int, float]
    residual: List[Tuple[Hashable, Hashable, float]]
    links: int
    unknowns: int
    rms: float
    notes: List[str] = field(default_factory=list)
    dim: int = 2

    @property
    def spare(self) -> int:
        return self.links - self.unknowns


def _frame(pts: List[List[float]], dim: int) -> List[List[float]]:
    """Move free-floating coordinates into the layout frame: point 0 at the
    origin, point 1 on +x, point 2 in the xy plane on the +y side.
    """
    o = pts[0] + [0.0] * (3 - len(pts[0]))
    rel = [_sub(p + [0.0] * (3 - len(p)), o) for p in pts]
    if len(rel) < 2:
        return rel
    e1 = rel[1]
    n1 = _norm(e1) or 1.0
    e1 = [v / n1 for v in e1]
    e2 = [0.0, 0.0, 0.0]
    if dim >= 2:
        for p in rel[2:]:
            t = _dot(p, e1)
            v = [p[i] - t * e1[i] for i in range(3)]
            if _norm(v) > 1e-6:
                e2 = [x / _norm(v) for x in v]
                break
    e3 = _cross(e1, e2) if dim == 3 else [0.0, 0.0, 0.0]
    return [[_dot(p, e1), _dot(p, e2), _dot(p, e3)] for p in rel]


def solve_layout(links: List[Link], order: List[Hashable], heights: Dict[Hashable, float],
                 dim: int = 2, estimate_delays: bool = False,
                 prior: Optional[Dict[int, Tuple[float, float]]] = None,
                 known: Optional[Dict[Tuple[Hashable, Hashable], float]] = None,
                 side: int = 1, up: int = 1, z_hint: Optional[Dict[Hashable, float]] = None,
                 iters: int = 80, tape_sigma: float = 0.01) -> LayoutResult:
    """Positions of every node in 1, 2 or 3 dimensions, optionally with each
    board's range offset b.

    Distances alone leave the layout free to slide, turn and mirror. The
    frame is pinned by the order of the fixed boards:

      order[0]  (the hub)         the origin
      order[1]  (first anchor)    on the +x axis
      order[2]  (second anchor)   on the +y side (side=-1: -y)       dim >= 2
      order[3]  (third anchor)    above the plane of the first three
                                  (up=-1: below)                     dim 3

    dim 1  every node on the x axis; heights are ignored.
    dim 2  x and y; every node at its height from `heights` (default 0).
    dim 3  a node with a height keeps it and gets x and y; a node without
           one gets x, y and z (order[0..2] without heights are at z = 0).
           Heights for every fixed board give a level, floor-aligned frame;
           with none the frame is the plane of the hub and first two anchors.

    Cauchy-weighted Levenberg-Marquardt, started from classical MDS, then
    each remaining node (a tag) is re-placed from its ranges to the fixed
    boards if that fits better, and the solve repeats.
    """
    if dim not in (1, 2, 3):
        raise ValueError("dim must be 1, 2 or 3")
    prior = prior or {}
    known = known or {}
    z_hint = z_hint or {}
    nodes: List[Hashable] = list(order)
    for ln in links:
        for k in (ln.a, ln.b):
            if k not in nodes:
                nodes.append(k)
    ni = {k: i for i, k in enumerate(nodes)}
    boards = sorted({ln.ba for ln in links} | {ln.bb for ln in links})
    notes: List[str] = []
    n = len(nodes)
    if n < 2 or not links:
        raise ValueError("need ranges between at least two boards")

    def base_z(k: int) -> float:
        return heights.get(nodes[k], 0.0) if dim >= 2 else 0.0

    def free_axes(k: int) -> Tuple[int, ...]:
        if k == 0:
            return ()
        if dim == 1 or k == 1:
            return (0,)
        if dim == 2 or k == 2 or nodes[k] in heights:
            return (0, 1)
        return (0, 1, 2)

    if dim == 3:
        with_h = [k for k in order[:3] if k in heights]
        if with_h and len(with_h) < min(len(order), 3):
            notes.append("heights given for only some of the hub and first two anchors: the "
                         "others are taken as 0. Give all of them, or none.")
    level = dim == 3 and any(k in heights for k in order)   # z values are real heights

    # Parameter vector: the free coordinates of each node, then b per board.
    index: List[Tuple[int, int]] = [(k, ax) for k in range(n) for ax in free_axes(k)]
    slot = {ka: i for i, ka in enumerate(index)}
    npos = len(index)
    b_index = {a: npos + i for i, a in enumerate(boards)}
    npar = npos + (len(boards) if estimate_delays else 0)

    def unpack(par: List[float]) -> Tuple[List[List[float]], Dict[int, float]]:
        pts = [[0.0, 0.0, base_z(k)] for k in range(n)]
        for i, (k, ax) in enumerate(index):
            pts[k][ax] = par[i]
        bs = {a: par[b_index[a]] for a in boards} if estimate_delays else {}
        return pts, bs

    def pack(pts: List[List[float]], bs: Dict[int, float]) -> List[float]:
        par = [pts[k][ax] for k, ax in index]
        if estimate_delays:
            par += [bs.get(a, prior.get(a, (0.0, 0.3))[0]) for a in boards]
        return par

    # ---- Starting layout: MDS on the link means (minus prior offsets);
    # missing pairs get the shortest path through measured ones.
    def guess_z(k: int) -> float:
        key = nodes[k]
        return heights.get(key, z_hint.get(key, 0.0)) if dim >= 2 else 0.0

    flat = dim == 2 or level          # start from horizontal distances
    inf = float("inf")
    d = [[0.0 if i == j else inf for j in range(n)] for i in range(n)]
    for ln in links:
        off = (prior.get(ln.ba, (0, 0))[0] + prior.get(ln.bb, (0, 0))[0]) if estimate_delays else 0
        i, j = ni[ln.a], ni[ln.b]
        v = max(ln.mean - off, 0.05)
        if flat:
            dz = guess_z(i) - guess_z(j)
            v = math.sqrt(max(v * v - dz * dz, 0.0025))
        d[i][j] = d[j][i] = min(d[i][j], v)
    for k in range(n):
        for i in range(n):
            for j in range(n):
                if d[i][k] + d[k][j] < d[i][j]:
                    d[i][j] = d[i][k] + d[k][j]
    if any(d[i][j] == inf for i in range(n) for j in range(n)):
        raise ValueError("ranges do not connect all boards")
    mds_dim = 2 if flat else dim
    raw = classical_mds(d, mds_dim) if n > 2 else [[0.0] * mds_dim, [d[0][1]] + [0.0] * (mds_dim - 1)]
    pts0 = _frame([list(p) for p in raw], mds_dim)
    for k in range(n):
        if flat:
            pts0[k][2] = guess_z(k)
        elif dim == 3 and nodes[k] in heights:
            pts0[k][2] = heights[nodes[k]]
    # Mirror conventions for the start (enforced again after the solve).
    if dim >= 2 and len(order) > 2 and pts0[2][1] * side < 0:
        for p in pts0:
            p[1] = -p[1]
    if dim == 3 and not level and len(order) > 3 and pts0[3][2] * up < 0:
        for p in pts0:
            p[2] = -p[2]

    # ---- Residuals: (value, {parameter: derivative}, robust weight)
    def residuals(par_: List[float], robust: bool):
        pts, bs = unpack(par_)
        rows = []
        for ln in links:
            i, j = ni[ln.a], ni[ln.b]
            dv = _sub(pts[i], pts[j])
            dist = _norm(dv) or 1e-9
            pred = dist + (bs.get(ln.ba, 0.0) + bs.get(ln.bb, 0.0))
            sg = math.sqrt(ln.var)
            r = (ln.mean - pred) / sg
            g: Dict[int, float] = {}
            for k, sgn in ((i, 1.0), (j, -1.0)):
                for ax in free_axes(k):
                    p = slot[(k, ax)]
                    g[p] = g.get(p, 0.0) - sgn * dv[ax] / dist / sg
            if estimate_delays:
                for a in (ln.ba, ln.bb):
                    g[b_index[a]] = g.get(b_index[a], 0.0) - 1.0 / sg
            w = 1.0 / (1.0 + (r / 2.385) ** 2) if robust else 1.0
            rows.append((r, g, w))
        if estimate_delays:
            for a in boards:
                mu, sg = prior.get(a, (0.0, 0.3))
                rows.append(((bs[a] - mu) / sg, {b_index[a]: 1.0 / sg}, 1.0))
        for (ka, kb), dist_true in known.items():
            if ka not in ni or kb not in ni:
                continue
            i, j = ni[ka], ni[kb]
            dv = _sub(pts[i], pts[j])
            dist = _norm(dv) or 1e-9
            g = {}
            for k, sgn in ((i, 1.0), (j, -1.0)):
                for ax in free_axes(k):
                    p = slot[(k, ax)]
                    g[p] = g.get(p, 0.0) + sgn * dv[ax] / dist / tape_sigma
            rows.append(((dist - dist_true) / tape_sigma, g, 1.0))
        return rows

    def cost(rows) -> float:
        return sum(w * r * r for r, _, w in rows)

    def refine(par: List[float]) -> List[float]:
        lam = 1e-3
        for it in range(iters):
            robust = it >= 3
            rows = residuals(par, robust)
            jtj = [[0.0] * npar for _ in range(npar)]
            jtr = [0.0] * npar
            for r, g, w in rows:
                for p, gp in g.items():
                    jtr[p] += w * gp * r
                    for q, gq in g.items():
                        jtj[p][q] += w * gp * gq
            c0 = cost(rows)
            improved = False
            for _ in range(10):
                a = [[jtj[i][j] + (lam * (jtj[i][i] + 1e-9) if i == j else 0.0)
                      for j in range(npar)] for i in range(npar)]
                try:
                    step = solve(a, [-v for v in jtr])
                except ValueError:
                    lam *= 10
                    continue
                trial = [par[i] + step[i] for i in range(npar)]
                c1 = cost([(r, g, w) for (r, g, _), (_, _, w) in
                           zip(residuals(trial, robust), rows)])
                if c1 < c0:
                    par, lam, improved = trial, max(lam / 3, 1e-9), True
                    break
                lam *= 10
            if not improved or abs(c0 - cost(residuals(par, robust))) < 1e-10:
                break
        return par

    par = refine(pack(pts0, {}))

    # ---- Re-place each remaining node from its ranges to the fixed boards.
    # MDS can leave a tag on the wrong side of the anchors, where the solve
    # cannot get it back out.
    fixed_idx = {ni[k] for k in order}
    pts, bs = unpack(par)
    moved = False
    for k in range(n):
        if k in fixed_idx or dim == 1:
            continue
        mine = [(ln, ni[ln.b] if ni[ln.a] == k else ni[ln.a]) for ln in links
                if (ni[ln.a] == k) != (ni[ln.b] == k)]
        mine = [(ln, o) for ln, o in mine if o in fixed_idx]
        ax = free_axes(k)
        if len(mine) < len(ax) + 1:
            continue
        anc = [tuple(pts[o]) for _, o in mine]
        rng = [ln.mean - bs.get(ln.ba, 0.0) - bs.get(ln.bb, 0.0) for ln, _ in mine]
        fx = fix_position(anc, rng, len(ax), z=pts[k][2])
        if fx is None:
            continue
        now = math.sqrt(sum((_norm(_sub(pts[k], a)) - r) ** 2 for a, r in zip(anc, rng))
                        / len(rng))
        if fx.rms < now - 0.01:
            pts[k] = list(fx.pos)
            moved = True
    if moved:
        par = refine(pack(pts, bs))
    pts, bs = unpack(par)

    # ---- Frame conventions (exact symmetries of the fit).
    if pts[1][0] < 0:
        for p in pts:
            p[0] = -p[0]
    if dim >= 2:
        ref = next((p for p in pts[2:] if abs(p[1]) > 1e-6), None)
        if ref is not None and ref[1] * side < 0:
            for p in pts:
                p[1] = -p[1]
    if dim == 3 and not level:
        ref3 = next((pts[k] for k in range(3, n) if abs(pts[k][2]) > 1e-6), None)
        if ref3 is not None and ref3[2] * up < 0:
            for p in pts:
                p[2] = -p[2]
    par = pack(pts, bs)

    sigma_b: Dict[int, float] = {}
    if estimate_delays:
        rows = residuals(par, True)
        jtj = [[0.0] * npar for _ in range(npar)]
        for _, g, w in rows:
            for p, gp in g.items():
                for q, gq in g.items():
                    jtj[p][q] += w * gp * gq
        try:
            cov = inverse(jtj)
            sigma_b = {a: math.sqrt(max(cov[b_index[a]][b_index[a]], 0.0)) for a in boards}
        except ValueError:
            notes.append("delay covariance singular")

    res = []
    sq = 0.0
    for ln in links:
        i, j = ni[ln.a], ni[ln.b]
        e = ln.mean - _norm(_sub(pts[i], pts[j])) - bs.get(ln.ba, 0.0) - bs.get(ln.bb, 0.0)
        res.append((ln.a, ln.b, e))
        sq += e * e
    unknowns = npar
    nlinks = len({(min(str(l.a), str(l.b)), max(str(l.a), str(l.b))) for l in links}) + len(known)
    if estimate_delays and nlinks < unknowns:
        notes.append(f"{nlinks} links for {unknowns} unknowns: the delays stay close to their "
                     "prior (factory values). Add tape-measured distances (--dist or --pos), "
                     "more boards, or move the tags and range again (--data file1 --data file2).")
    if not estimate_delays and nlinks < unknowns:
        notes.append(f"{nlinks} links for {unknowns} unknowns: the layout is not determined.")
    fixed_pts = [pts[ni[k]] for k in order]
    if dim >= 2 and len(fixed_pts) > dim:
        ext = extents(fixed_pts)
        if ext[dim - 1] < max(0.10, 0.05 * ext[0]):
            shape = "on one line" if dim == 2 else "in one plane"
            notes.append(f"the fixed boards are nearly {shape} (spread {ext[dim - 1] * 100:.0f} cm "
                         f"across it): the {'y' if dim == 2 else 'z'} coordinate is poorly "
                         f"determined. Move an anchor, or use --dim {dim - 1}.")
    return LayoutResult({k: (pts[ni[k]][0], pts[ni[k]][1], pts[ni[k]][2]) for k in nodes},
                        bs, sigma_b, res, nlinks, unknowns,
                        math.sqrt(sq / len(links)), notes, dim)
