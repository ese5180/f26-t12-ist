"""A simulated hub and boards that speak the hub's `@` line protocol.

Used by `istcal.py --sim ...` and the tests, so the whole host flow (identify,
bench calibration, field calibration, tracking) runs without hardware. Each
simulated board has a true position and a true antenna delay; measured ranges
follow the same model as the firmware's: true distance plus both boards'
delay errors, Gaussian noise and occasional multipath outliers.

Like the real hub, the simulated one only works with boards it has
identified (`scan`) and has the `mode` command.
"""
from __future__ import annotations

import math
import random
import time
from dataclasses import dataclass, field
from typing import Dict, Iterator, List, Optional, Set, Tuple

from .protocol import ANT_DELAY_NOMINAL, M_PER_DTU

_A = 121.74
MODES = ("idle", "track", "bench", "field")
FW_VERSION = "1.3.0"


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
    # While tracking: an ellipse (cx, cy, rx, ry, rad/s). ry = 0 moves the tag
    # back and forth along x, for the one-dimensional setup.
    motion: Optional[Tuple[float, float, float, float, float]] = None

    def where(self, t: Optional[float]) -> Tuple[float, float, float]:
        """Position at time t; t None (calibration) means standing still."""
        if self.motion is None or t is None:
            return self.pos
        cx, cy, rx, ry, w = self.motion
        return (cx + rx * math.cos(w * t), cy + ry * math.sin(w * t), self.pos[2])


# Anchor places, in the order they are used. One anchor: a line along x. Two:
# a plane. The third is raised, so three span all three dimensions.
ANCHOR_SPOTS = [(4.0, 0.0, 1.0), (4.0, 3.0, 1.0), (0.0, 3.0, 2.2), (2.0, 4.5, 1.6),
                (5.5, 1.5, 1.0), (-1.5, 1.5, 2.0)]


def default_layout(n: Optional[int] = None, seed: int = 1, anchors: Optional[int] = None,
                   tags: Optional[int] = None) -> List[SimBoard]:
    """One hub, then anchors, then tags.

    Give the counts (`anchors`, `tags`), or just the total `n` (at least 3),
    which is split about evenly. The hub is at the origin, the first anchor on
    +x and the second on the +y side, as the layout convention expects. With
    one anchor the tags sit and move on the hub-anchor line; with two, in the
    plane of the fixed boards; with three or more, 0.3 m above the hub.

    Each board's true delay is its factory value plus a few units, and its
    factory (OTP) value differs from the nominal 16436.
    """
    if anchors is None or tags is None:
        if n is None or n < 3:
            raise ValueError("simulate at least 3 boards (hub, anchor, tag)")
        tags = max(1, (n - 1) // 2)
        anchors = n - 1 - tags
    if anchors < 1 or tags < 1:
        raise ValueError("simulate at least one anchor and one tag")
    rng = random.Random(seed)
    boards = []
    for i in range(1 + anchors + tags):
        role = "hub" if i == 0 else ("anchor" if i <= anchors else "tag")
        motion = None
        if role == "hub":
            pos = (0.0, 0.0, 1.0)
        elif role == "anchor":
            pos = ANCHOR_SPOTS[(i - 1) % len(ANCHOR_SPOTS)]
        else:
            k = i - anchors - 1
            w = 0.6 + 0.1 * i
            if anchors == 1:
                pos = (1.2 + 0.9 * k, 0.0, 1.0)
                motion = (2.0, 0.0, 1.2 + 0.2 * (i % 3), 0.0, w)
            else:
                pos = (1.2 + 0.9 * k, 1.0 + 0.6 * (k % 2), 1.0 if anchors == 2 else 1.3)
                rad = 0.8 + 0.2 * (i % 3)
                motion = (2.0, 1.5, rad, rad, w)
        factory = 16460 + rng.randint(-15, 15)
        true = factory + rng.uniform(-8, 8)
        # Addresses rise in placement order, so anchor1 (lowest anchor address)
        # is the one on +x and the simulator frame matches the layout convention.
        addr = 0x1000 + 0x0400 * i + rng.randint(0, 0x3FF)
        boards.append(SimBoard(addr, f"{rng.getrandbits(64):016x}", role, pos, true,
                               otp=(factory << 16) | factory, motion=motion))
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
    moving: bool = False    # tags move only while tracking
    pace: bool = False      # run tracking in real time (interactive use)
    stop: bool = False      # set by the link: end the running command
    mode: str = "idle"
    _rng: random.Random = field(init=False)

    def __post_init__(self) -> None:
        self._rng = random.Random(self.seed)
        self.by_addr: Dict[int, SimBoard] = {b.addr: b for b in self.boards}
        self.hub = self.boards[0]
        self.identified: Set[int] = set()   # filled by scan
        self.silent: Set[int] = set()       # boards that do not answer a scan

    # ---- line formatting ----

    def _id(self) -> str:
        h = self.hub
        return (f"@I {h.addr:04x} {h.hwid} {h.otp:08x} {h.delay} 1500 {h.cal_id} hub 2")

    def _hello(self, b: SimBoard) -> str:
        pos = b.stored or (0, 0, 0)
        return (f"@N {b.addr:04x} {b.hwid} {b.otp:08x} {b.delay} {b.cal_id} {b.role} "
                f"{1 if b.stored else 0} {pos[0]} {pos[1]} {pos[2]} {FW_VERSION} 2")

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
        fn = getattr(self, "_cmd_" + cmd, None)
        if fn is None:
            yield f"@E unknown command '{cmd}'"
            return
        try:
            yield from fn(args)
        except NotIdentified as e:
            yield f"@E {e.addr:04x} not identified: scan first"
        except (ValueError, KeyError, IndexError):
            yield f"@E {cmd}: bad arguments"

    def _board(self, s: str) -> SimBoard:
        """A board the hub may use: itself, or one it has identified."""
        b = self.by_addr.get(int(s, 16))
        if b is None or (b is not self.hub and b.addr not in self.identified):
            raise NotIdentified(int(s, 16))
        return b

    def _boards(self, s: str) -> List[SimBoard]:
        return [self._board(x) for x in s.split(",")]

    def _roster(self) -> Tuple[List[SimBoard], List[SimBoard]]:
        """(fixed boards: hub then anchors, tags) among the identified ones."""
        known = [b for b in self.boards[1:] if b.addr in self.identified]
        return ([self.hub] + [b for b in known if b.role == "anchor"],
                [b for b in known if b.role == "tag"])

    def _cmd_id(self, args):
        yield self._id()

    def _cmd_scan(self, args):
        rounds = int(args[0]) if args else 3
        self.identified = {b.addr for b in self.boards[1:] if b.addr not in self.silent}
        yield self._hello(self.hub)
        for r in range(rounds):
            if r == 0:
                for b in self.boards[1:]:
                    if b.addr in self.identified:
                        yield self._hello(b)
            yield f"@S {r} {len(self.identified)}"
        yield f"@D scan {len(self.identified) + 1}"

    def _status(self) -> str:
        fixed, tags = self._roster()
        na = len(fixed) - 1
        return f"@M {self.mode} {min(na, 3)} {na} {len(tags)}"

    def _cmd_mode(self, args):
        if not args:
            yield self._status()
            return
        m = args[0]
        rounds = int(args[1]) if len(args) > 1 else 0
        if m not in MODES or rounds < 0:
            raise ValueError(m)
        fixed, tags = self._roster()
        if (m == "track" and (len(fixed) < 2 or not tags)) or \
                (m == "field" and len(fixed) < 2) or (m == "bench" and len(fixed) + len(tags) < 2):
            yield f"@E mode {m}: too few identified boards (scan)"
            return
        self.mode = m
        yield self._status()
        if m == "idle":
            return
        try:
            if m == "track":
                yield from self._track(rounds, tags, fixed)
            elif m == "bench":
                yield from self._ring(rounds, fixed + tags, "ring")
            else:
                yield from self._ring(rounds, fixed, "field", tags)
        finally:
            self.mode = "idle"
        yield self._status()

    def _cmd_pair(self, args):
        a, b, n = self._board(args[0]), self._board(args[1]), int(args[2])
        ok = 0
        for _ in range(n):
            lines, k = self._exchange(a, [b])
            ok += k
            yield from lines
        yield f"@D pair {ok} {n}"

    def _ring(self, rounds: int, boards: List[SimBoard], name: str,
              tags: Optional[List[SimBoard]] = None):
        """All pairs of `boards`, then (field mode) every tag to all of them.
        rounds 0: until stopped.
        """
        ok = total = r = 0
        while (rounds == 0 or r < rounds) and not self.stop:
            r += 1
            for i, init in enumerate(boards):
                others = boards[:i] + boards[i + 1:]
                lines, k = self._exchange(init, others)
                ok += k
                total += len(others)
                yield from lines
            for tag in tags or []:
                lines, k = self._exchange(tag, boards)
                ok += k
                total += len(boards)
                yield from lines
            if rounds == 0 and self.pace:
                time.sleep(0.05)
        yield f"@D {name} {ok} {total}"

    def _cmd_ring(self, args):
        rounds = int(args[0])
        if rounds < 1:
            raise ValueError(rounds)
        yield from self._ring(rounds, self._boards(args[1]), "ring")

    def _track(self, rounds: int, tags: List[SimBoard], anchors: List[SimBoard]):
        yield f"@A {self.period_ms} {len(anchors)}"
        self.moving = True
        cyc = 0
        try:
            while (rounds == 0 or cyc < rounds) and not self.stop:
                self.t = cyc * self.period_ms / 1000.0
                for tag in tags:
                    lines, ok = self._exchange(tag, anchors)
                    yield from lines
                    yield f"@K {cyc} {tag.addr:04x} {ok} {len(anchors)}"
                cyc += 1
                if self.pace:
                    time.sleep(self.period_ms / 1000.0)
        finally:
            self.moving = False
        yield f"@T {cyc}"

    def _cmd_track(self, args):
        rounds, tags = int(args[0]), self._boards(args[1])
        anchors = [self.hub] + [b for b in self._boards(args[2]) if b is not self.hub]
        yield from self._track(rounds, tags, anchors)

    def truth(self, a: int, b: int) -> float:
        """True distance between two (still) boards, for tests and demos."""
        return math.dist(self.by_addr[a].pos, self.by_addr[b].pos)

    def _cmd_setcal(self, args):
        b = self._board(args[0])
        delay = int(args[1])
        b.delay = delay or ANT_DELAY_NOMINAL
        b.cal_id = int(args[2]) if len(args) > 2 and delay else 0
        yield f"@C {b.addr:04x} 0 {b.delay}"

    def _cmd_setpos(self, args):
        b = self._board(args[0])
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


class NotIdentified(Exception):
    def __init__(self, addr: int) -> None:
        super().__init__(f"{addr:04x}")
        self.addr = addr
