"""A simulated hub and boards that speak the hub's `@` line protocol.

Used by `istcal.py --sim N` and the tests, so the whole host flow (scan,
delay calibration, layout, tracking) runs without hardware. Each simulated
board has a true position and a true antenna delay; measured ranges follow
the same model as the firmware's: true distance plus both boards' delay
errors, Gaussian noise and occasional multipath outliers.
"""
from __future__ import annotations

import math
import random
from dataclasses import dataclass, field
from typing import Dict, Iterator, List, Optional, Tuple

from .protocol import ANT_DELAY_NOMINAL, M_PER_DTU

_A = 121.74


@dataclass
class SimBoard:
    addr: int
    hwid: str
    role: str
    pos: Tuple[float, float, float]
    true_delay: float               # per-direction delay that would be exact
    delay: int = ANT_DELAY_NOMINAL  # programmed
    cal_id: int = 0
    otp: int = 0
    stored: Optional[Tuple[int, int, int]] = None
    motion: Optional[Tuple[float, float, float, float]] = None  # cx, cy, radius, rad/s

    def where(self, t: Optional[float]) -> Tuple[float, float, float]:
        """Position at time t; t None (calibration) means standing still."""
        if self.motion is None or t is None:
            return self.pos
        cx, cy, rad, w = self.motion
        return (cx + rad * math.cos(w * t), cy + rad * math.sin(w * t), self.pos[2])


def default_layout(n: int, seed: int = 1) -> List[SimBoard]:
    """n >= 3 boards: one hub, then anchors and tags alternately.

    Fixed boards sit on a 4 m x 3 m rectangle (corners first); tags start
    inside it. Each board's true delay is its factory value plus a few
    units, and its factory (OTP) value differs from the nominal 16436.
    """
    if n < 3:
        raise ValueError("simulate at least 3 boards (hub, anchor, tag)")
    rng = random.Random(seed)
    n_tags = max(1, (n - 1) // 2)
    n_anchors = n - 1 - n_tags
    corners = [(4.0, 0.0), (4.0, 3.0), (0.0, 3.0), (2.0, 4.5), (5.5, 1.5), (-1.5, 1.5)]
    boards = []
    for i in range(n):
        role = "hub" if i == 0 else ("anchor" if i <= n_anchors else "tag")
        if role == "hub":
            pos = (0.0, 0.0, 1.0)
        elif role == "anchor":
            cx, cy = corners[(i - 1) % len(corners)]
            pos = (cx, cy, 1.0)
        else:
            k = i - n_anchors - 1
            pos = (1.2 + 0.9 * k, 1.0 + 0.6 * (k % 2), 1.0)
        factory = 16460 + rng.randint(-15, 15)
        true = factory + rng.uniform(-8, 8)
        # Addresses rise in placement order, so anchor1 (lowest anchor address)
        # is the one on +x and the simulator frame matches the layout convention.
        addr = 0x1000 + 0x0400 * i + rng.randint(0, 0x3FF)
        b = SimBoard(addr, f"{rng.getrandbits(64):016x}", role, pos, true,
                     otp=(factory << 16) | factory)
        if role == "tag":
            cx, cy = 2.0, 1.5
            b.motion = (cx, cy, 0.8 + 0.2 * (i % 3), 0.6 + 0.1 * i)
        boards.append(b)
    return boards


@dataclass
class SimHub:
    boards: List[SimBoard]
    noise: float = 0.02
    outlier_rate: float = 0.02
    fail_rate: float = 0.01
    seed: int = 2
    period_ms: int = 100
    t: float = 0.0
    seq: int = 0
    raw: bool = False
    moving: bool = False  # tags move only while tracking
    _rng: random.Random = field(init=False)

    def __post_init__(self) -> None:
        self._rng = random.Random(self.seed)
        self.by_addr: Dict[int, SimBoard] = {b.addr: b for b in self.boards}
        self.hub = self.boards[0]

    # ---- line formatting ----

    def _id(self) -> str:
        h = self.hub
        return (f"@I {h.addr:04x} {h.hwid} {h.otp:08x} {h.delay} 1500 {h.cal_id} hub 2")

    def _hello(self, b: SimBoard) -> str:
        pos = b.stored or (0, 0, 0)
        return (f"@N {b.addr:04x} {b.hwid} {b.otp:08x} {b.delay} {b.cal_id} {b.role} "
                f"{1 if b.stored else 0} {pos[0]} {pos[1]} {pos[2]} 1.2.0 2")

    def _diag(self, dist: float, nlos: bool) -> str:
        pacc = 118
        rx = -62 - 20 * math.log10(max(dist, 0.3)) + self._rng.gauss(0, 0.5)
        fp = rx - (self._rng.uniform(11, 16) if nlos else self._rng.uniform(1.5, 4))
        cir = int(10 ** ((rx + _A) / 10) * pacc * pacc / 131072)
        f = int(math.sqrt(10 ** ((fp + _A) / 10) * pacc * pacc / 3))
        return f"{f} {f} {f} {max(cir, 1)} {pacc}"

    def measure(self, a: SimBoard, b: SimBoard) -> Tuple[float, bool]:
        t = self.t if self.moving else None
        pa, pb = a.where(t), b.where(t)
        dist = math.dist(pa, pb)
        offset = M_PER_DTU * ((a.true_delay - a.delay) + (b.true_delay - b.delay))
        nlos = self._rng.random() < self.outlier_rate
        extra = self._rng.uniform(0.2, 0.8) if nlos else 0.0
        return dist + offset + self._rng.gauss(0, self.noise) + extra, nlos

    def _exchange(self, init: SimBoard, resp: List[SimBoard]) -> Tuple[List[str], int]:
        self.seq = (self.seq + 1) & 0xFF
        lines, ok = [], 0
        for r in resp:
            if self._rng.random() < self.fail_rate:
                lines.append(f"@F {self.seq} {init.addr:04x} {r.addr:04x} 4")
                continue
            m, nlos = self.measure(init, r)
            extra = ""
            if self.raw:
                db = 1500 * 65536
                da = 1000 * 65536 + 7
                tof = m / M_PER_DTU
                ra = int(round(2 * tof + db))
                rb = int(round(2 * tof + da))
                extra = f" {ra} {rb} {da} {db}"
            lines.append(f"@R {self.seq} {init.addr:04x} {r.addr:04x} {int(round(m * 1000))} "
                         f"{self._diag(m, nlos)}{extra}")
            ok += 1
        self.t += 0.004 + 0.002 * len(resp)
        return lines, ok

    # ---- commands ----

    def handle(self, line: str) -> Iterator[str]:
        f = line.split()
        if f and f[0] == "uwb":
            f = f[1:]
        if not f:
            return
        cmd, args = f[0], f[1:]
        try:
            yield from getattr(self, "_cmd_" + cmd)(args)
        except AttributeError:
            yield f"@E unknown command '{cmd}'"
        except (ValueError, KeyError, IndexError):
            yield f"@E bad arguments for {cmd}"

    def _boards(self, s: str) -> List[SimBoard]:
        return [self.by_addr[int(x, 16)] for x in s.split(",")]

    def _cmd_id(self, args):
        yield self._id()

    def _cmd_scan(self, args):
        rounds = int(args[0]) if args else 3
        yield self._hello(self.hub)
        for r in range(rounds):
            if r == 0:
                for b in self.boards[1:]:
                    yield self._hello(b)
            yield f"@S {r} {len(self.boards) - 1}"
        yield f"@D scan {len(self.boards)}"

    def _cmd_pair(self, args):
        a, b, n = self.by_addr[int(args[0], 16)], self.by_addr[int(args[1], 16)], int(args[2])
        ok = 0
        for _ in range(n):
            lines, k = self._exchange(a, [b])
            ok += k
            yield from lines
        yield f"@D pair {ok} {n}"

    def _cmd_ring(self, args):
        rounds, boards = int(args[0]), self._boards(args[1])
        ok = total = 0
        for _ in range(rounds):
            for i, init in enumerate(boards):
                others = boards[:i] + boards[i + 1:]
                lines, k = self._exchange(init, others)
                ok += k
                total += len(others)
                yield from lines
        yield f"@D ring {ok} {total}"

    def _cmd_track(self, args):
        rounds, tags = int(args[0]), self._boards(args[1])
        anchors = [self.hub] + [b for b in self._boards(args[2]) if b is not self.hub]
        rounds = rounds or 50
        yield f"@A {self.period_ms} {len(anchors)}"
        self.moving = True
        try:
            for cyc in range(rounds):
                self.t = cyc * self.period_ms / 1000.0
                for tag in tags:
                    lines, ok = self._exchange(tag, anchors)
                    yield from lines
                    yield f"@K {cyc} {tag.addr:04x} {ok} {len(anchors)}"
        finally:
            self.moving = False
        yield f"@T {rounds}"

    def truth(self, a: int, b: int) -> float:
        """True distance between two (still) boards, for tests and demos."""
        return math.dist(self.by_addr[a].pos, self.by_addr[b].pos)

    def _cmd_setcal(self, args):
        b = self.by_addr[int(args[0], 16)]
        delay = int(args[1])
        b.delay = delay or ANT_DELAY_NOMINAL
        b.cal_id = int(args[2]) if len(args) > 2 and delay else 0
        yield f"@C {b.addr:04x} 0 {b.delay}"

    def _cmd_setpos(self, args):
        b = self.by_addr[int(args[0], 16)]
        xyz = (int(args[1]), int(args[2]), int(args[3]))
        flags = int(args[4]) if len(args) > 4 else 0
        if flags & 4:
            b.stored = None
        elif flags & 1:
            if b.role == "tag":
                yield f"@P {b.addr:04x} -1"
                return
            b.stored = xyz
        if flags & 5:
            yield f"@P {b.addr:04x} 0"

    def _cmd_timing(self, args):
        yield f"@G 1500 1000 1000 {self.period_ms} {int(self.raw)}"

    def _cmd_raw(self, args):
        self.raw = args[0] != "0"
        yield f"@G 1500 1000 1000 {self.period_ms} {int(self.raw)}"

    def _cmd_stop(self, args):
        return iter(())
