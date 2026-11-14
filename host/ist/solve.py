"""Calibration and positioning math, in plain Python (no numpy needed).

Problem sizes are tiny (at most a few dozen boards), so small dense solvers
are plenty. All lengths are metres.

Range model (docs/uwb-calibration-algorithms.md section 6.1):

    measured_ij = |p_i - p_j| + b_i + b_j + noise

b_i is board i's range offset from a wrong antenna delay. With the delay d_i
programmed for both TX and RX, the board's corrected delay is
d_i + b_i / M_PER_DTU (protocol.M_PER_DTU = 4.69 mm per unit).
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
    pos: Dict[Hashable, Tuple[float, float, float]]
    b: Dict[int, float]
    sigma_b: Dict[int, float]
    residual: List[Tuple[Hashable, Hashable, float]]
    links: int
    unknowns: int
    rms: float
    notes: List[str] = field(default_factory=list)

    @property
    def spare(self) -> int:
        return self.links - self.unknowns


def solve_layout(links: List[Link], order: List[Hashable], heights: Dict[Hashable, float],
                 estimate_delays: bool = False,
                 prior: Optional[Dict[int, Tuple[float, float]]] = None,
                 known: Optional[Dict[Tuple[Hashable, Hashable], float]] = None,
                 side: int = 1, iters: int = 60, tape_sigma: float = 0.01) -> LayoutResult:
    """2D positions of every node (fixed heights), optionally with each
    board's range offset b.

    order[0] is the origin, order[1] lies on the +x axis and order[2] (if
    any) on the +y side (side=-1: -y side). That convention fixes the
    translation, rotation and mirror image that distances alone cannot.
    Cauchy-weighted Levenberg-Marquardt, started from classical MDS.
    """
    prior = prior or {}
    known = known or {}
    nodes: List[Hashable] = list(order)
    for ln in links:
        for k in (ln.a, ln.b):
            if k not in nodes:
                nodes.append(k)
    ni = {k: i for i, k in enumerate(nodes)}
    boards = sorted({ln.ba for ln in links} | {ln.bb for ln in links})
    notes: List[str] = []
    if len(nodes) < 2 or not links:
        raise ValueError("need ranges between at least two boards")

    # Starting layout: MDS on the link means (minus prior offsets); missing
    # pairs get the shortest path through measured ones.
    n = len(nodes)
    inf = float("inf")
    d = [[0.0 if i == j else inf for j in range(n)] for i in range(n)]
    for ln in links:
        off = (prior.get(ln.ba, (0, 0))[0] + prior.get(ln.bb, (0, 0))[0]) if estimate_delays else 0
        i, j = ni[ln.a], ni[ln.b]
        v = max(ln.mean - off, 0.05)
        dz = heights.get(ln.a, 0.0) - heights.get(ln.b, 0.0)
        v = math.sqrt(max(v * v - dz * dz, 0.0025))
        d[i][j] = d[j][i] = min(d[i][j], v)
    for k in range(n):
        for i in range(n):
            for j in range(n):
                if d[i][k] + d[k][j] < d[i][j]:
                    d[i][j] = d[i][k] + d[k][j]
    if any(d[i][j] == inf for i in range(n) for j in range(n)):
        raise ValueError("ranges do not connect all boards")
    xy = classical_mds(d, 2) if n > 2 else [[0.0, 0.0], [d[0][1], 0.0]]

    def align(pts: List[List[float]]) -> List[List[float]]:
        ox, oy = pts[0]
        pts = [[p[0] - ox, p[1] - oy] for p in pts]
        ang = math.atan2(pts[1][1], pts[1][0])
        c, s = math.cos(-ang), math.sin(-ang)
        pts = [[c * p[0] - s * p[1], s * p[0] + c * p[1]] for p in pts]
        ref = next((p for p in pts[2:] if abs(p[1]) > 1e-6), None)
        if ref is not None and ref[1] * side < 0:
            pts = [[p[0], -p[1]] for p in pts]
        return pts

    xy = align(xy)

    # Unknowns: node1.x, then x,y of nodes 2.., then b per board.
    def unpack(par: List[float]):
        pts = [[0.0, 0.0], [par[0], 0.0]]
        for k in range(2, n):
            pts.append([par[1 + 2 * (k - 2)], par[2 + 2 * (k - 2)]])
        bs = {}
        if estimate_delays:
            base = 1 + 2 * (n - 2)
            bs = {a: par[base + i] for i, a in enumerate(boards)}
        return pts, bs

    par = [xy[1][0]] + [v for k in range(2, n) for v in xy[k]]
    if estimate_delays:
        par += [prior.get(a, (0.0, 0.3))[0] for a in boards]
    npar = len(par)
    b_index = {a: 1 + 2 * (n - 2) + i for i, a in enumerate(boards)}

    def pos_index(k: int) -> Tuple[Optional[int], Optional[int]]:
        if k == 0:
            return None, None
        if k == 1:
            return 0, None
        return 1 + 2 * (k - 2), 2 + 2 * (k - 2)

    def residuals(par_: List[float], robust: bool):
        pts, bs = unpack(par_)
        rows = []  # (residual, {param: derivative}, weight)
        for ln in links:
            i, j = ni[ln.a], ni[ln.b]
            dx, dy = pts[i][0] - pts[j][0], pts[i][1] - pts[j][1]
            dz = heights.get(ln.a, 0.0) - heights.get(ln.b, 0.0)
            dist = math.sqrt(dx * dx + dy * dy + dz * dz) or 1e-9
            pred = dist + (bs.get(ln.ba, 0.0) + bs.get(ln.bb, 0.0))
            sg = math.sqrt(ln.var)
            r = (ln.mean - pred) / sg
            g: Dict[int, float] = {}
            for k, sgn in ((i, 1.0), (j, -1.0)):
                ix, iy = pos_index(k)
                if ix is not None:
                    g[ix] = g.get(ix, 0.0) - sgn * dx / dist / sg
                if iy is not None:
                    g[iy] = g.get(iy, 0.0) - sgn * dy / dist / sg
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
            dx, dy = pts[i][0] - pts[j][0], pts[i][1] - pts[j][1]
            dz = heights.get(ka, 0.0) - heights.get(kb, 0.0)
            dist = math.sqrt(dx * dx + dy * dy + dz * dz) or 1e-9
            g = {}
            for k, sgn in ((i, 1.0), (j, -1.0)):
                ix, iy = pos_index(k)
                if ix is not None:
                    g[ix] = g.get(ix, 0.0) + sgn * dx / dist / tape_sigma
                if iy is not None:
                    g[iy] = g.get(iy, 0.0) + sgn * dy / dist / tape_sigma
            rows.append(((dist - dist_true) / tape_sigma, g, 1.0))
        return rows

    def cost(rows) -> float:
        return sum(w * r * r for r, _, w in rows)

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
        if not improved or (improved and abs(c0 - cost(residuals(par, robust))) < 1e-10):
            break

    pts, bs = unpack(par)
    if n > 2:
        ref = next((p for p in pts[2:] if abs(p[1]) > 1e-6), None)
        if ref is not None and ref[1] * side < 0:
            pts = [[p[0], -p[1]] for p in pts]
    if pts[1][0] < 0:
        pts = [[-p[0], p[1]] for p in pts]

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
        dx, dy = pts[i][0] - pts[j][0], pts[i][1] - pts[j][1]
        dz = heights.get(ln.a, 0.0) - heights.get(ln.b, 0.0)
        e = ln.mean - math.sqrt(dx * dx + dy * dy + dz * dz) - bs.get(ln.ba, 0.0) - bs.get(ln.bb, 0.0)
        res.append((ln.a, ln.b, e))
        sq += e * e
    unknowns = (2 * n - 3) + (len(boards) if estimate_delays else 0)
    nlinks = len({(min(str(l.a), str(l.b)), max(str(l.a), str(l.b))) for l in links}) + len(known)
    if estimate_delays and nlinks < unknowns:
        notes.append(f"{nlinks} links for {unknowns} unknowns: the delays stay close to their "
                     "prior (factory values). Add a tape-measured distance (--dist), more "
                     "boards, or move the tags and range again (--data file1 --data file2).")
    if not estimate_delays and nlinks < unknowns:
        notes.append(f"{nlinks} links for {unknowns} unknowns: the layout is not determined.")
    return LayoutResult({k: (pts[ni[k]][0], pts[ni[k]][1], heights.get(k, 0.0)) for k in nodes},
                        bs, sigma_b, res, nlinks, unknowns,
                        math.sqrt(sq / len(links)), notes)


# --------------------------------------------------------------------------
# Tag positions
# --------------------------------------------------------------------------

def fix_2d(anchors: Sequence[Tuple[float, float, float]], ranges: Sequence[float],
           z_tag: float = 0.0, prev: Optional[Tuple[float, float]] = None,
           side: int = 1) -> Optional[Tuple[float, float, float]]:
    """(x, y, rms residual) from slant ranges to anchors at known positions.

    Two anchors: the circle intersection on the `side` of the line anchor0
    -> anchor1 (or the one nearer the previous fix). Three or more:
    Huber-weighted Gauss-Newton.
    """
    pts = [(a[0], a[1], math.sqrt(max(r * r - (a[2] - z_tag) ** 2, 0.0)))
           for a, r in zip(anchors, ranges)]
    if len(pts) < 2:
        return None
    if len(pts) == 2:
        (x0, y0, r0), (x1, y1, r1) = pts
        dx, dy = x1 - x0, y1 - y0
        d = math.hypot(dx, dy)
        if d < 1e-6:
            return None
        a = (r0 * r0 - r1 * r1 + d * d) / (2 * d)
        h = math.sqrt(max(r0 * r0 - a * a, 0.0))
        mx, my = x0 + a * dx / d, y0 + a * dy / d
        cands = [(mx - h * dy / d, my + h * dx / d), (mx + h * dy / d, my - h * dx / d)]
        if prev is not None and h > 0.05:
            best = min(cands, key=lambda c: math.hypot(c[0] - prev[0], c[1] - prev[1]))
        else:
            best = cands[0] if side >= 0 else cands[1]
        resid = abs(math.hypot(best[0] - x0, best[1] - y0) - r0)
        return best[0], best[1], resid

    if prev is not None:
        x, y = prev
    else:
        x0, y0, r0 = pts[0]
        a_rows, b_rows = [], []
        for xk, yk, rk in pts[1:]:
            a_rows.append([2 * (xk - x0), 2 * (yk - y0)])
            b_rows.append(r0 * r0 - rk * rk + xk * xk - x0 * x0 + yk * yk - y0 * y0)
        ata = [[sum(r[i] * r[j] for r in a_rows) for j in range(2)] for i in range(2)]
        atb = [sum(r[i] * b for r, b in zip(a_rows, b_rows)) for i in range(2)]
        try:
            x, y = solve(ata, atb)
        except ValueError:
            x = sum(p[0] for p in pts) / len(pts)
            y = sum(p[1] for p in pts) / len(pts)
    for _ in range(12):
        jtj = [[0.0, 0.0], [0.0, 0.0]]
        jtr = [0.0, 0.0]
        for xk, yk, rk in pts:
            d = math.hypot(x - xk, y - yk) or 1e-9
            r = d - rk
            w = 1.0 if abs(r) < 0.15 else 0.15 / abs(r)
            g = ((x - xk) / d, (y - yk) / d)
            for i in range(2):
                jtr[i] += w * g[i] * r
                for j in range(2):
                    jtj[i][j] += w * g[i] * g[j]
        try:
            sx, sy = solve(jtj, [-jtr[0], -jtr[1]])
        except ValueError:
            break
        x, y = x + sx, y + sy
        if abs(sx) + abs(sy) < 1e-5:
            break
    rms = math.sqrt(sum((math.hypot(x - xk, y - yk) - rk) ** 2 for xk, yk, rk in pts) / len(pts))
    return x, y, rms


class Ekf2D:
    """Constant-velocity Kalman filter that takes ranges one at a time,
    gating each against its prediction (blocked paths read long).
    """

    def __init__(self, x: float, y: float, accel: float = 2.0, sigma: float = 0.10):
        self.s = [x, y, 0.0, 0.0]
        self.p = [[0.25, 0, 0, 0], [0, 0.25, 0, 0], [0, 0, 1.0, 0], [0, 0, 0, 1.0]]
        self.accel = accel
        self.sigma = sigma
        self.rejected = 0

    def predict(self, dt: float) -> None:
        dt = max(dt, 0.0)
        f = [[1, 0, dt, 0], [0, 1, 0, dt], [0, 0, 1, 0], [0, 0, 0, 1]]
        self.s = [sum(f[i][k] * self.s[k] for k in range(4)) for i in range(4)]
        fp = [[sum(f[i][k] * self.p[k][j] for k in range(4)) for j in range(4)] for i in range(4)]
        self.p = [[sum(fp[i][k] * f[j][k] for k in range(4)) for j in range(4)] for i in range(4)]
        q = self.accel ** 2
        dt2, dt3, dt4 = dt * dt, dt ** 3 / 2, dt ** 4 / 4
        for i, j, v in ((0, 0, dt4), (1, 1, dt4), (0, 2, dt3), (2, 0, dt3), (1, 3, dt3),
                        (3, 1, dt3), (2, 2, dt2), (3, 3, dt2)):
            self.p[i][j] += q * v

    def update(self, anchor: Tuple[float, float, float], rng: float, z_tag: float = 0.0,
               gate: float = 9.0) -> bool:
        ax, ay, az = anchor
        dx, dy, dz = self.s[0] - ax, self.s[1] - ay, z_tag - az
        pred = math.sqrt(dx * dx + dy * dy + dz * dz) or 1e-9
        h = [dx / pred, dy / pred, 0.0, 0.0]
        ph = [sum(self.p[i][k] * h[k] for k in range(4)) for i in range(4)]
        s = sum(h[i] * ph[i] for i in range(4)) + self.sigma ** 2
        innov = rng - pred
        if innov * innov / s > gate:
            self.rejected += 1
            return False
        self.rejected = 0
        k = [v / s for v in ph]
        self.s = [self.s[i] + k[i] * innov for i in range(4)]
        self.p = [[self.p[i][j] - k[i] * ph[j] for j in range(4)] for i in range(4)]
        return True
