"""istcal: identify the boards, calibrate them and track tags through the hub.

The hub board does the radio work in the mode this program selects (track,
bench, field) and forwards raw ranges; this program does the math. The hub
plus one anchor work in one dimension, plus two anchors in two, plus three
in three.

Every command writes to cal_out/<time>-<command>/ (raw.log with every line
sent and received, plus CSV/JSON results) and keeps the latest roster,
calibration and layout in cal_out/ itself, so later steps find them.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import shlex
import sys
import time
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

from .link import BleLink, Link, LinkError, SerialLink, SimLink, find_hub_port
from .protocol import (ANT_DELAY_MAX, ANT_DELAY_MIN, ANT_DELAY_NOMINAL, M_PER_DTU, Board, Fail,
                       Message, Range, Simple, parse_line)
from .solve import (DelayResult, Ekf, Link as LayoutLink, PairStat, extents, fix_position,
                    max_dim, pair_stats, solve_delays, solve_layout)

Vec = Tuple[float, float, float]
AXES = "xyz"
DIM_NAME = {1: "1D (a line)", 2: "2D (a plane)", 3: "3D"}
RANGE_SIGMA = 0.10      # range noise assumed by the tracking filter (m)


class Abort(Exception):
    pass


def say(msg: str = "") -> None:
    print(msg, flush=True)


def warn(msg: str) -> None:
    print(f"warning: {msg}", file=sys.stderr, flush=True)


# --------------------------------------------------------------------------
# Session: a link, the roster and the output folder
# --------------------------------------------------------------------------

class Session:
    def __init__(self, link: Link, out: Path, command: str, verbose: bool = False) -> None:
        self.link = link
        self.out = out
        self.verbose = verbose
        self._log = None
        self.roster: List[Board] = []
        out.mkdir(parents=True, exist_ok=True)
        self.begin(command)
        self.load_roster()
        self.set_verbose(verbose)

    def begin(self, command: str) -> None:
        """Start a new output folder (one per command)."""
        stamp = time.strftime("%Y%m%d-%H%M%S")
        run_dir = self.out / f"{stamp}-{command}"
        n = 1
        while run_dir.exists():
            n += 1
            run_dir = self.out / f"{stamp}-{command}-{n}"
        run_dir.mkdir(parents=True)
        self.run_dir = run_dir
        if self._log is not None:
            self._log.close()
        self._log = open(run_dir / "raw.log", "w", encoding="utf-8")
        self.link.log = self._log

    def set_verbose(self, on: bool) -> None:
        """Echo every line to and from the hub on the terminal."""
        self.verbose = on
        self.link.echo = (lambda line: say(f"    hub {line}")) if on else None

    def close(self) -> None:
        self.link.log = None
        self.link.echo = None
        if self._log is not None:
            self._log.close()
            self._log = None

    # ---- roster ----

    def load_roster(self) -> None:
        p = self.out / "roster.json"
        if p.exists():
            self.roster = [Board.from_json(d) for d in json.loads(p.read_text())]

    def save_roster(self) -> None:
        data = json.dumps([b.to_json() for b in self.roster], indent=2)
        (self.out / "roster.json").write_text(data)
        (self.run_dir / "roster.json").write_text(data)

    def board(self, key: str) -> Board:
        key = key.strip().lower()
        for b in self.roster:
            if key in (b.name, f"{b.addr:04x}") or (key == b.role and
                                                     sum(x.role == b.role for x in self.roster) == 1):
                return b
        raise Abort(f"unknown board '{key}'; identified: {', '.join(b.name for b in self.roster)}")

    def name(self, addr: int) -> str:
        for b in self.roster:
            if b.addr == addr:
                return b.name
        return f"{addr:04x}"

    @property
    def hub(self) -> Board:
        for b in self.roster:
            if b.role == "hub":
                return b
        raise Abort("no hub in the roster; run scan")

    @property
    def anchors(self) -> List[Board]:
        return sorted((b for b in self.roster if b.role == "anchor"), key=lambda b: b.addr)

    @property
    def fixed(self) -> List[Board]:
        """The boards that do not move: the hub, then the anchors."""
        return [b for b in self.roster if b.role == "hub"] + self.anchors

    @property
    def tags(self) -> List[Board]:
        return sorted((b for b in self.roster if b.role == "tag"), key=lambda b: b.addr)

    def delays(self) -> Dict[int, int]:
        return {b.addr: b.delay for b in self.roster}

    # ---- running hub commands ----

    def run(self, cmd: str, done: Callable[[Message], bool], idle: float = 5.0,
            on_msg: Optional[Callable[[Message], None]] = None) -> List[Message]:
        """Send one command and collect its @ messages until done(msg)."""
        self.link.drain()
        try:
            self.link.send(cmd)
        except LinkError as e:
            raise Abort(str(e))
        msgs: List[Message] = []
        last = time.time()
        while True:
            line = self.link.read_line(0.2)
            if line is None:
                if not self.link.alive:
                    raise Abort(f"the {self.link.name} link to the hub was lost")
                if time.time() - last > idle:
                    raise Abort(f"no answer from the hub for {idle:.0f} s after '{cmd}'")
                continue
            msg = parse_line(line, time.time())
            if msg is None:
                continue
            last = time.time()
            if isinstance(msg, Simple) and msg.kind == "E":
                text = " ".join(msg.fields)
                if "unknown command" in text and cmd.split()[0] == "mode":
                    raise Abort("the hub firmware has no `mode` command: update the hub to "
                                "dwm1001_twr 1.3.0 or later")
                raise Abort(f"hub: {text} (command '{cmd}')")
            if isinstance(msg, Simple) and msg.kind == "W":
                warn("hub: " + " ".join(msg.fields))
            msgs.append(msg)
            if on_msg is not None:
                on_msg(msg)
            if done(msg):
                return msgs

    def stop_hub(self, wait: float = 3.0) -> None:
        """Put the hub back in idle and wait until it says so (or goes quiet)."""
        try:
            self.link.send("mode idle")
        except LinkError:
            return
        end = time.time() + wait
        quiet = time.time()
        while time.time() < end and time.time() - quiet < 1.0:
            line = self.link.read_line(0.1)
            if line is None:
                continue
            quiet = time.time()
            m = parse_line(line)
            if isinstance(m, Simple) and (m.kind == "T" or (m.kind == "M" and
                                                            m.fields[:1] == ["idle"])):
                # @T is followed by @M idle when a mode was running.
                end = min(end, time.time() + 0.3)

    def identify(self, rounds: int = 3, quiet: bool = False) -> List[Board]:
        """Have the hub identify the boards in range (its `scan`).

        The hub only works with boards it has identified, and this refreshes
        what the PC knows about each one (delay in use, stored position).
        """
        done = is_done("D", "scan")
        try:
            msgs = self.run(f"scan {rounds}", done, idle=5.0)
        except Abort as e:
            if "busy" not in str(e):
                raise
            say("the hub is busy (a mode is running): stopping it first")
            self.stop_hub()
            msgs = self.run(f"scan {rounds}", done, idle=5.0)
        boards: Dict[int, Board] = {}
        for m in msgs:
            if isinstance(m, Board):
                boards[m.addr] = m
        self.roster = list(boards.values())
        assign_names(self.roster)
        self.save_roster()
        if not quiet:
            print_roster(self)
        return self.roster

    def hub_mode(self) -> List[str]:
        """The hub's @M fields: mode, dimensions, anchors, tags."""
        msgs = self.run("mode", is_done("M"), idle=3.0)
        return msgs[-1].fields


def is_done(kind: str, first: Optional[str] = None) -> Callable[[Message], bool]:
    def f(m: Message) -> bool:
        return isinstance(m, Simple) and m.kind == kind and (first is None or
                                                              (m.fields[:1] == [first]))
    return f


# --------------------------------------------------------------------------
# scan: identify the boards
# --------------------------------------------------------------------------

def assign_names(boards: List[Board]) -> None:
    for role in ("anchor", "tag"):
        group = sorted((b for b in boards if b.role == role), key=lambda b: b.addr)
        for i, b in enumerate(group, 1):
            b.name = f"{role}{i}" if len(group) > 1 else role
    for b in boards:
        if b.role == "hub":
            b.name = "hub"


def print_roster(s: Session) -> None:
    say(f"{len(s.roster)} boards identified:")
    say(f"  {'name':<9} {'addr':<5} {'role':<7} {'hardware id':<17} {'delay':>6} "
        f"{'factory':>7} {'bench cal':>10}  field position (mm)")
    for b in sorted(s.roster, key=lambda b: (("hub", "anchor", "tag").index(b.role)
                                             if b.role in ("hub", "anchor", "tag") else 3, b.addr)):
        fac = b.factory_delay
        pos = "%d %d %d" % b.pos_mm if b.has_pos else "-"
        say(f"  {b.name:<9} {b.addr:04x}  {b.role:<7} {b.hwid:<17} {b.delay:>6} "
            f"{fac if fac else '-':>7} {b.cal_id if b.cal_id else '-':>10}  {pos}")
    na, nt = len(s.anchors), len(s.tags)
    dim = max_dim(na)
    if dim:
        say(f"  {na} anchor(s), {nt} tag(s): calibration and tracking in {DIM_NAME[dim]}")
    if na < 1 or nt < 1 or sum(b.role == "hub" for b in s.roster) != 1:
        warn("the smallest working set is one hub, one anchor and one tag "
             "(one more dimension per extra anchor, up to three)")
    hw = [b.hwid for b in s.roster]
    if len(set(hw)) != len(hw):
        warn("two boards report the same hardware ID")
    ad = [b.addr for b in s.roster]
    if len(set(ad)) != len(ad):
        warn("two boards have the same UWB address")


def identify_briefly(s: Session) -> None:
    """Identify the boards and say in one line what was found."""
    s.identify(quiet=True)
    na, nt = len(s.anchors), len(s.tags)
    dim = max_dim(na)
    say(f"{len(s.roster)} boards identified: hub, {na} anchor(s), {nt} tag(s)"
        + (f" -> {DIM_NAME[dim]}" if dim else ""))


def pick_dim(s: Session, requested: Optional[int], n_anchors: Optional[int] = None) -> int:
    """Dimensions to solve in: one per anchor up to three, or fewer on request."""
    na = len(s.anchors) if n_anchors is None else n_anchors
    most = max_dim(na)
    if most < 1:
        raise Abort("no anchor identified: one hub, one anchor and one tag are the minimum")
    if requested and requested > most:
        raise Abort(f"--dim {requested} needs {requested} anchors besides the hub; "
                    f"{na} identified")
    return requested or most


def cmd_status(s: Session, args) -> None:
    s.identify()
    f = s.hub_mode()
    say(f"\nhub mode: {f[0]}   (hub firmware reports {f[1]} dimension(s), "
        f"{f[2]} anchor(s), {f[3]} tag(s))")
    cal = [b for b in s.roster if b.cal_id]
    say(f"bench calibration (antenna delays): {len(cal)} of {len(s.roster)} boards"
        + ("" if len(cal) == len(s.roster) else
           "; not calibrated: " + ", ".join(b.name for b in s.roster if not b.cal_id)))
    lay = load_layout(s)
    if lay is None:
        say("field calibration (anchor positions): none")
    else:
        say(f"field calibration (anchor positions): {DIM_NAME[lay['dim']]}, {lay['time']}, "
            f"fit rms {lay['rms_m'] * 100:.1f} cm")
        for name, d in lay["boards"].items():
            say(f"  {name:<9} " + "  ".join(f"{AXES[i]} {d['pos_m'][i]:7.3f}" for i in range(3)))


# --------------------------------------------------------------------------
# Ranging: bench and field modes
# --------------------------------------------------------------------------

def write_ranges(s: Session, ranges: List[Range], name: str = "ranges.csv") -> Path:
    p = s.run_dir / name
    with open(p, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["t", "seq", "init", "resp", "init_name", "resp_name", "mm", "fp_dbm",
                    "rx_dbm", "nlos_db", "ra", "rb", "da", "db"])
        for r in ranges:
            fp, rx = r.diag.powers_dbm()
            w.writerow([f"{r.t:.3f}", r.seq, f"{r.init:04x}", f"{r.resp:04x}", s.name(r.init),
                        s.name(r.resp), r.mm, f"{fp:.1f}", f"{rx:.1f}", f"{rx - fp:.1f}",
                        *(r.raw or ("", "", "", ""))])
    return p


def read_ranges(path: Path) -> List[Range]:
    out = []
    with open(path, newline="") as f:
        for row in csv.DictReader(f):
            # Diagnostics are kept as powers in the CSV; rebuild a Diag that
            # reproduces them (the solver only needs the difference).
            nl = float(row["nlos_db"])
            out.append(Range(int(row["seq"]), int(row["init"], 16), int(row["resp"], 16),
                             int(row["mm"]), _diag_for(nl), None, float(row["t"])))
    return out


def _diag_for(nlos_db: float):
    from .protocol import Diag
    pacc = 100
    cir = 10000
    rx_lin = cir * 131072.0
    fp_sum = rx_lin / (10 ** (nlos_db / 10))
    f = int(math.sqrt(fp_sum / 3))
    return Diag(f, f, f, cir, pacc)


def run_ranging(s: Session, cmd: str, what: str, done: Callable[[Message], bool]) -> List[Range]:
    """Run a ranging command on the hub and return its ranges."""
    say(what + " ...")
    t0 = time.time()
    try:
        msgs = s.run(cmd, done, idle=8.0)
    except KeyboardInterrupt:
        say("interrupted: stopping the hub")
        s.stop_hub()
        raise Abort("interrupted")
    ranges = [m for m in msgs if isinstance(m, Range)]
    fails = [m for m in msgs if isinstance(m, Fail)]
    total = len(ranges) + len(fails)
    say(f"  {len(ranges)} of {total} ranges in {time.time() - t0:.1f} s")
    if fails:
        why: Dict[str, int] = {}
        for f in fails:
            why[f.why] = why.get(f.why, 0) + 1
        say("  failed: " + ", ".join(f"{v} {k}" for k, v in why.items()))
    write_ranges(s, ranges)
    return ranges


def run_ring(s: Session, boards: Sequence[Board], rounds: int) -> List[Range]:
    """All pairs of the given boards (the hub's `ring`)."""
    if len(boards) < 2:
        raise Abort("ranging needs at least two boards")
    lst = ",".join(f"{b.addr:04x}" for b in boards)
    return run_ranging(s, f"ring {rounds} {lst}",
                       f"ranging all pairs of {len(boards)} boards "
                       f"({', '.join(b.name for b in boards)}), {rounds} rounds",
                       is_done("D", "ring"))


def run_bench(s: Session, rounds: int) -> List[Range]:
    """Bench calibration mode: every identified board ranges every other."""
    return run_ranging(s, f"mode bench {rounds}",
                       f"bench calibration mode: all pairs of {len(s.roster)} boards "
                       f"({', '.join(b.name for b in s.roster)}), {rounds} rounds",
                       is_done("M", "idle"))


def run_field(s: Session, rounds: int) -> List[Range]:
    """Field calibration mode: fixed boards range each other, tags range to them."""
    tags = f" and {len(s.tags)} tag(s)" if s.tags else ""
    return run_ranging(s, f"mode field {rounds}",
                       f"field calibration mode: {len(s.fixed)} fixed boards "
                       f"({', '.join(b.name for b in s.fixed)}){tags}, {rounds} rounds",
                       is_done("M", "idle"))


def print_stats(s: Session, stats: Dict[Tuple[int, int], PairStat]) -> None:
    say(f"  {'pair':<20} {'n':>5} {'mean (m)':>9} {'std (cm)':>9} {'rx-fp dB':>9}")
    for (a, b), st in sorted(stats.items(), key=lambda kv: (s.name(kv[0][0]), s.name(kv[0][1]))):
        flag = "  multipath?" if (st.std == st.std and st.std > 0.10) or st.nlos_db > 10 else ""
        say(f"  {s.name(a) + '-' + s.name(b):<20} {st.n:>5} {st.mean:>9.3f} "
            f"{st.std * 100:>9.1f} {st.nlos_db:>9.1f}{flag}")


# --------------------------------------------------------------------------
# Calibration corrections
# --------------------------------------------------------------------------

def correction_m(delays: Dict[int, int], a: int, b: int) -> float:
    """What the boards' stored antenna delays take off a range between a and
    b, compared with the nominal delay (m). Adding it back gives the range an
    uncalibrated system would have measured.
    """
    return M_PER_DTU * ((delays.get(a, ANT_DELAY_NOMINAL) - ANT_DELAY_NOMINAL) +
                        (delays.get(b, ANT_DELAY_NOMINAL) - ANT_DELAY_NOMINAL))


def calibrated(s: Session) -> bool:
    return any(b.delay != ANT_DELAY_NOMINAL for b in s.roster)


# --------------------------------------------------------------------------
# bench: antenna-delay calibration
# --------------------------------------------------------------------------

def parse_vec(text: str, what: str) -> Vec:
    try:
        v = [float(x) for x in text.split(",")]
    except ValueError:
        v = []
    if not 1 <= len(v) <= 3:
        raise Abort(f"{what}: expected x[,y[,z]] in metres, e.g. 2.0 or 2.0,1.5")
    return (v + [0.0, 0.0])[0], (v + [0.0, 0.0])[1], (v + [0.0, 0.0])[2]


def parse_named(s: Session, items: Optional[Sequence[str]], opt: str) -> Dict[int, Vec]:
    """--pos / --anchor NAME=x[,y[,z]] -> {address: position}."""
    out: Dict[int, Vec] = {}
    for it in items or []:
        if "=" not in it:
            raise Abort(f"{opt} '{it}': expected name=x[,y[,z]]")
        name, val = it.split("=", 1)
        out[s.board(name).addr] = parse_vec(val, f"{opt} '{it}'")
    return out


def parse_dists(s: Session, items: Optional[Sequence[str]],
                pos: Optional[Dict[int, Vec]] = None) -> Dict[Tuple[int, int], float]:
    """Known distances: every pair of boards with a --pos, then --dist."""
    out: Dict[Tuple[int, int], float] = {}
    for a, pa in (pos or {}).items():
        for b, pb in (pos or {}).items():
            if a < b:
                out[(a, b)] = math.dist(pa, pb)
    for it in items or []:
        try:
            names, val = it.split("=")
            a, b = names.split("-")
            d = float(val)
        except ValueError:
            raise Abort(f"--dist '{it}': expected name-name=metres, e.g. hub-anchor=2.000")
        ba, bb = s.board(a), s.board(b)
        out[(min(ba.addr, bb.addr), max(ba.addr, bb.addr))] = d
    return out


def priors(boards: Sequence[Board], sigma: float) -> Dict[int, Tuple[float, float]]:
    """Range-offset prior per board from its factory (OTP) delay."""
    out = {}
    for b in boards:
        fac = b.factory_delay
        if fac is not None:
            out[b.addr] = (M_PER_DTU * (fac - b.delay), sigma)
        else:
            out[b.addr] = (0.0, 0.30)
    return out


def apply_delays(s: Session, new: Dict[int, int], cal_id: Optional[int] = None) -> None:
    """Store antenna delays on the boards (0 clears a board's calibration)."""
    cal_id = int(time.strftime("%Y%m%d")) if cal_id is None else cal_id
    for addr, d in new.items():
        b = next(x for x in s.roster if x.addr == addr)
        msgs = s.run(f"setcal {addr:04x} {d} {cal_id if d else 0}", is_done("C"), idle=3.0)
        res = [m for m in msgs if isinstance(m, Simple) and m.kind == "C"][-1].fields
        rc, in_use = int(res[1]), int(res[2])
        if rc != 0:
            warn(f"{b.name}: storing the delay failed ({rc})")
        else:
            b.delay, b.cal_id = in_use, (cal_id if d else 0)
            say(f"  {b.name}: {'stored' if d else 'cleared, now'} {in_use}"
                + (f" (cal_id {cal_id})" if d else ""))
    s.save_roster()


def session_links(s: Session, sessions: List[List[Range]], only: Optional[set] = None,
                  uncorrected: bool = False) -> List[LayoutLink]:
    """Links for the layout solver. Fixed boards keep one position across
    sessions; a tag gets a new position in each session (it may have moved).
    `only` limits the boards; `uncorrected` puts the antenna-delay corrections
    back, as if the boards were not bench-calibrated.
    """
    roles = {b.addr: b.role for b in s.roster}
    delays = s.delays()
    links = []
    for k, sess in enumerate(sessions):
        for (a, c), st in pair_stats(sess).items():
            if only is not None and (a not in only or c not in only):
                continue
            ka = a if roles.get(a) != "tag" else (k, a)
            kc = c if roles.get(c) != "tag" else (k, c)
            mean = st.mean + (correction_m(delays, a, c) if uncorrected else 0.0)
            links.append(LayoutLink(ka, kc, a, c, mean, st.var_mean + 0.02 ** 2))
    return links


def cmd_bench(s: Session, args) -> Optional[DelayResult]:
    """Bench calibration: each board's antenna delay."""
    identify_briefly(s)
    boards = s.roster
    if len(boards) < 2:
        raise Abort("bench calibration needs the hub and at least one identified board")
    if args.clear:
        say("\nclearing the stored antenna delays (back to the nominal "
            f"{ANT_DELAY_NOMINAL}):")
        apply_delays(s, {b.addr: 0 for b in boards})
        return None
    known = parse_dists(s, args.dist, parse_named(s, args.pos, "--pos"))
    if args.data:
        sessions = [read_ranges(Path(p)) for p in args.data]
        say(f"using {sum(len(x) for x in sessions)} ranges from {len(sessions)} file(s)")
    else:
        sessions = [run_bench(s, args.rounds)]
    prior = priors(boards, args.prior_sigma)
    pooled = pair_stats([r for sess in sessions for r in sess])
    print_stats(s, pooled)

    res: Optional[DelayResult] = None
    if known:
        res = solve_delays(pooled, known, prior)
        b, sig = res.b, res.sigma
        say(f"\nantenna delays from {len(res.used)} measured distance(s) "
            f"({res.spare:+d} spare equations; the factory value fills the rest)")
        for p, e in sorted(res.residual.items()):
            say(f"  residual {s.name(p[0])}-{s.name(p[1])}: {e * 100:+.1f} cm")
        for p, why in res.dropped.items():
            warn(f"{s.name(p[0])}-{s.name(p[1])} not used: {why}")
        if res.spare < 0:
            warn("fewer measured distances than boards: boards without a tape-measured link "
                 "keep their factory delay. Give every board a --pos, or every pair a --dist.")
    else:
        dim = pick_dim(s, args.dim)
        say(f"\nno --pos or --dist given: self-calibration of delays and layout together, "
            f"in {DIM_NAME[dim]}")
        try:
            lay = solve_layout(session_links(s, sessions), [b.addr for b in s.fixed], {},
                               dim=dim, estimate_delays=True, prior=prior, side=args.side)
        except ValueError as e:
            raise Abort(f"bench: {e}")
        b, sig = lay.b, lay.sigma_b
        for note in lay.notes:
            warn(note)
        say(f"  layout fit rms {lay.rms * 100:.1f} cm, {lay.links} links, "
            f"{lay.unknowns} unknowns")

    new: Dict[int, int] = {}
    say(f"\n  {'board':<9} {'delay':>6} {'offset (cm)':>12} {'+-':>6} {'new':>6}")
    for bd in boards:
        if bd.addr not in b:
            continue
        nd = int(round(bd.delay + b[bd.addr] / M_PER_DTU))
        nd = min(max(nd, ANT_DELAY_MIN), ANT_DELAY_MAX)
        new[bd.addr] = nd
        say(f"  {bd.name:<9} {bd.delay:>6} {b[bd.addr] * 100:>12.1f} "
            f"{sig.get(bd.addr, float('nan')) * 100:>6.1f} {nd:>6}")
    result = {
        "time": time.strftime("%Y-%m-%d %H:%M:%S"),
        "known": {f"{s.name(a)}-{s.name(c)}": d for (a, c), d in known.items()},
        "boards": {s.name(a): {"addr": f"{a:04x}", "offset_m": b[a],
                               "sigma_m": sig.get(a), "new_delay": new[a]} for a in new},
    }
    for p in (s.run_dir / "calibration.json", s.out / "calibration.json"):
        p.write_text(json.dumps(result, indent=2))
    if args.dry_run:
        say("\n--dry-run: nothing stored")
    else:
        say("\nstoring the new delays on the boards:")
        apply_delays(s, new)
        if load_layout(s) is not None:
            say("the antenna delays changed: run `field` again before tracking")
        say("check with: istcal.py ring  (pair means should now match the true distances)")
    return res


# --------------------------------------------------------------------------
# field: fixed-board positions
# --------------------------------------------------------------------------

def parse_heights(s: Session, items: Optional[Sequence[str]]) -> Dict[int, float]:
    out = {}
    for it in items or []:
        try:
            name, val = it.split("=")
            out[s.board(name).addr] = float(val)
        except ValueError:
            raise Abort(f"--z '{it}': expected name=metres")
    return out


def load_layout(s: Session) -> Optional[dict]:
    p = s.out / "layout.json"
    if not p.exists():
        return None
    data = json.loads(p.read_text())
    data.setdefault("dim", 2)
    return data


def frame_order(s: Session, names: Optional[Sequence[str]]) -> List[Board]:
    """The fixed boards in frame order: the hub, then the anchors (the first
    on +x, the second on the +y side, the third above). --order picks which
    anchors come first.
    """
    fixed = s.fixed
    if not names:
        return fixed
    first = [s.board(n) for n in names]
    for b in first:
        if b.role != "anchor":
            raise Abort(f"--order takes anchors; {b.name} is a {b.role}")
    return fixed[:1] + first + [b for b in fixed[1:] if b not in first]


def cmd_field(s: Session, args) -> Dict[str, Vec]:
    """Field calibration: where the hub and the anchors are."""
    identify_briefly(s)
    fixed = frame_order(s, args.order)
    if args.clear:
        say("\nclearing the stored positions:")
        for b in fixed:
            s.run(f"setpos {b.addr:04x} 0 0 0 4", is_done("P"), idle=3.0)
            b.has_pos = False
            say(f"  {b.name}: cleared")
        s.save_roster()
        p = s.out / "layout.json"
        if p.exists():
            p.unlink()
        return {}
    if len(fixed) < 2:
        raise Abort("field calibration needs the hub and at least one identified anchor")
    dim = pick_dim(s, args.dim)
    # On a line a tag only helps if it really is on the line; anywhere else it
    # would stretch the result, so it is left out unless the operator says so.
    use_tags = bool(s.tags) and not args.fixed_only and (dim > 1 or args.tags_on_line)
    if args.data:
        sessions = [read_ranges(Path(p)) for p in args.data]
        say(f"using {sum(len(x) for x in sessions)} ranges from {len(sessions)} file(s)")
    elif args.fixed_only:
        sessions = [run_ring(s, fixed, args.rounds)]
    else:
        sessions = [run_field(s, args.rounds)]
    print_stats(s, pair_stats([r for sess in sessions for r in sess]))
    heights = parse_heights(s, args.z)
    known = parse_dists(s, args.dist)
    only = None if use_tags else {b.addr for b in fixed}
    roles = {b.addr: b.role for b in s.roster}

    def solve(uncorrected: bool):
        links = session_links(s, sessions, only, uncorrected)
        if not links:
            raise Abort("no ranges between the fixed boards: check that they see each other")
        hz, hint = {}, {}
        for ln in links:
            for key, addr in ((ln.a, ln.ba), (ln.b, ln.bb)):
                if addr in heights:
                    hz[key] = heights[addr]
                elif roles.get(addr, "tag") == "tag":
                    # A tag's height: fixed in 2D, a starting value in 3D.
                    if dim == 2:
                        hz[key] = args.tag_z
                    hint[key] = args.tag_z
        try:
            return solve_layout(links, [b.addr for b in fixed], hz, dim=dim, known=known,
                                side=args.side, up=args.up, z_hint=hint)
        except ValueError as e:
            raise Abort(f"field: {e}")

    lay = solve(False)
    raw = solve(True) if calibrated(s) else lay
    for note in lay.notes:
        warn(note)
    conv = {1: f"{fixed[1].name} on +x",
            2: f"{fixed[1].name} on +x, {fixed[min(2, len(fixed) - 1)].name} on the "
               f"{'+' if args.side > 0 else '-'}y side",
            3: f"{fixed[1].name} on +x, {fixed[min(2, len(fixed) - 1)].name} on the "
               f"{'+' if args.side > 0 else '-'}y side, {fixed[min(3, len(fixed) - 1)].name} "
               f"{'above' if args.up > 0 else 'below'}"}[dim]
    say(f"\nfield calibration in {DIM_NAME[dim]}: fit rms {lay.rms * 100:.1f} cm over "
        f"{lay.links} links ({lay.spare:+d} spare); hub at the origin, {conv}")
    if lay.spare <= 0:
        say("  (no spare ranges: the fit cannot show a bad range. A tape-measured "
            "distance or a tag in range adds a check.)")

    def nm(k) -> str:
        return s.name(k if isinstance(k, int) else k[1])

    for a, b, e in sorted(lay.residual, key=lambda r: -abs(r[2]))[:3]:
        say(f"  residual {nm(a)}-{nm(b)}: {e * 100:+.1f} cm")
    out: Dict[str, Vec] = {}
    head = "  ".join(f"{AXES[i] + ' (m)':>8}" for i in range(3))
    say(f"\n  {'board':<9} {head}")
    for b in fixed:
        out[b.name] = lay.pos[b.addr]
        say(f"  {b.name:<9} " + "  ".join(f"{v:>8.3f}" for v in lay.pos[b.addr]))
    if raw is not lay:
        shift = max(math.dist(lay.pos[b.addr], raw.pos[b.addr]) for b in fixed)
        say(f"  (without the antenna-delay corrections the layout would differ by up to "
            f"{shift * 100:.1f} cm)")

    # Where each tag stood: a check against a known mark.
    pos_fixed = {b.addr: lay.pos[b.addr] for b in fixed}
    stats = pair_stats([r for sess in sessions for r in sess])
    for t in (s.tags if len(sessions) == 1 else []):
        pairs = [(pos_fixed[f.addr], stats[tuple(sorted((t.addr, f.addr)))].mean)
                 for f in fixed if tuple(sorted((t.addr, f.addr))) in stats]
        fx = fix_position([p for p, _ in pairs], [r for _, r in pairs], dim,
                          z=heights.get(t.addr, args.tag_z))
        if fx is not None:
            extra = off_line_note(fx.off) if dim == 1 else ""
            say(f"  {t.name} stood at " + "  ".join(f"{AXES[i]} {fx.pos[i]:.3f}"
                                                    for i in range(max(dim, 1)))
                + f"  (fit rms {fx.rms * 100:.1f} cm{extra})")

    data = {"time": time.strftime("%Y-%m-%d %H:%M:%S"), "dim": dim, "rms_m": lay.rms,
            "delays": {f"{a:04x}": d for a, d in s.delays().items()},
            "boards": {b.name: {"addr": f"{b.addr:04x}", "pos_m": list(lay.pos[b.addr]),
                                "raw_pos_m": list(raw.pos[b.addr])} for b in fixed}}
    if args.dry_run:
        (s.run_dir / "layout.json").write_text(json.dumps(data, indent=2))
        say("\n--dry-run: positions not stored")
        return out
    for p in (s.run_dir / "layout.json", s.out / "layout.json"):
        p.write_text(json.dumps(data, indent=2))
    say("\nstoring positions on the fixed boards:")
    for b in fixed:
        x, y, z = (int(round(v * 1000)) for v in out[b.name])
        msgs = s.run(f"setpos {b.addr:04x} {x} {y} {z} 1", is_done("P"), idle=3.0)
        rc = int([m for m in msgs if isinstance(m, Simple) and m.kind == "P"][-1].fields[1])
        if rc:
            warn(f"{b.name}: storing the position failed ({rc})")
        else:
            b.has_pos, b.pos_mm = True, (x, y, z)
            say(f"  {b.name}: {x} {y} {z} mm")
    s.save_roster()
    return out


# --------------------------------------------------------------------------
# track
# --------------------------------------------------------------------------

def anchor_positions(s: Session, manual: Dict[int, Vec]) -> Tuple[Dict[int, Vec], Dict[int, Vec],
                                                                 Optional[int], str]:
    """Positions of the fixed boards for tracking: (with corrections, without
    corrections, the dimension they were solved in, where they came from).

    Positions given by hand (--anchor) win, then the saved field calibration,
    then what the boards themselves have stored.
    """
    on: Dict[int, Vec] = {}
    off: Dict[int, Vec] = {}
    dim = None
    source = []
    lay = load_layout(s)
    known = {b.addr for b in s.fixed}
    if lay is not None:
        dim = int(lay["dim"])
        for d in lay["boards"].values():
            a = int(d["addr"], 16)
            if a in known:
                on[a] = tuple(d["pos_m"])
                off[a] = tuple(d.get("raw_pos_m", d["pos_m"]))
        if on:
            source.append("field calibration")
            then = {int(a, 16): v for a, v in lay.get("delays", {}).items()}
            now = s.delays()
            if any(now.get(a) != v for a, v in then.items() if a in now):
                warn("the antenna delays changed since the field calibration: "
                     "run `field` again")
    stored = [b for b in s.fixed if b.addr not in on and b.has_pos]
    for b in stored:
        on[b.addr] = off[b.addr] = tuple(v / 1000.0 for v in b.pos_mm)
    if stored:
        source.append("positions stored on the boards")
    for a, p in manual.items():
        on[a] = off[a] = p
    if manual:
        source.append("--anchor")
        if s.hub.addr not in on:
            on[s.hub.addr] = off[s.hub.addr] = (0.0, 0.0, 0.0)
    return on, off, dim, " + ".join(source) or "none"


class Tracker:
    """Positions of one tag from its ranges, cycle by cycle."""

    def __init__(self, dim: int, z: float, use_ekf: bool) -> None:
        self.dim = dim
        self.z = z
        self.use_ekf = use_ekf
        self.ekf: Optional[Ekf] = None
        self.prev: Optional[Vec] = None
        self.last_t: Optional[float] = None

    def step(self, t: float, anchors: List[Vec], ranges: List[float]):
        """Returns (position, method, rms, off-line distance) or None."""
        dt = 0.0 if self.last_t is None else t - self.last_t
        self.last_t = t
        nan = float("nan")
        if self.ekf is not None:
            k = self.ekf
            k.predict(dt)
            off = nan
            if self.dim == 1:
                fx = fix_position(anchors, ranges, 1)
                used = 0
                if fx is not None:
                    off = fx.off
                    used = int(k.update_axis(0, fx.pos[0], fx.gain * RANGE_SIGMA ** 2))
                method = f"ekf {used}/1"
            else:
                used = sum(k.update(a, r, self.z) for a, r in zip(anchors, ranges))
                method = f"ekf {used}/{len(ranges)}"
            pos = k.position(self.z)
            if k.rejected > 6:
                self.ekf = None     # lost: start again from a fresh fix
            self.prev = pos
            return pos, method, nan, off
        fx = fix_position(anchors, ranges, self.dim, self.z, self.prev)
        if fx is None:
            return None
        if self.use_ekf:
            self.ekf = Ekf(fx.pos, self.dim, sigma=RANGE_SIGMA)
        self.prev = fx.pos
        return fx.pos, "fix", fx.rms, (fx.off if self.dim == 1 else nan)


def off_line_note(off: float) -> str:
    """Text for a 1D fix's distance from the line, or "" when it says nothing.

    Near the line that distance is the square root of a small difference of
    squared ranges, so a few centimetres of range noise show up as a few
    decimetres: only a large value means something.
    """
    if off != off or abs(off) < 0.5:
        return ""
    if off > 0:
        return f", fits {off:.1f} m off the line (or the ranges read long)"
    return f", ranges {-off:.1f} m short of reaching the line"


def fmt_pos(pos: Vec, dim: int) -> str:
    return "  ".join(f"{AXES[i]} {pos[i]:7.3f}" for i in range(dim))


def cmd_track(s: Session, args) -> List[dict]:
    """Tracking mode: positions of the tags, with or without the calibration
    corrections.
    """
    identify_briefly(s)
    tags = [s.board(t) for t in args.tags] if args.tags else s.tags
    if not tags:
        raise Abort("no tag identified")
    if not s.anchors:
        raise Abort("no anchor identified: one hub, one anchor and one tag are the minimum")
    manual = parse_named(s, args.anchor, "--anchor")
    pos_on, pos_off, lay_dim, source = anchor_positions(s, manual)
    n_placed = len(pos_on)
    dim = 0
    if n_placed >= 2:
        most = max_dim(n_placed - 1)
        dim = min(args.dim or lay_dim or most, most)
        if args.dim and args.dim > most:
            raise Abort(f"--dim {args.dim} needs {args.dim + 1} fixed boards with a position; "
                        f"{n_placed} have one")
    variants = {"on": ["on"], "off": ["off"], "both": ["on", "off"]}[args.cal]
    delays = s.delays()
    if "off" in variants and not calibrated(s):
        say("note: no board has a bench calibration, so there are no corrections to take "
            "off: both results are the same")
    places = {"on": pos_on, "off": pos_off}

    period_ms = int(s.run("timing", is_done("G"), idle=3.0)[-1].fields[3])
    rounds = max(1, math.ceil(args.seconds * 1000 / period_ms)) if args.seconds > 0 else 0
    if args.tags:
        cmd = (f"track {rounds} {','.join(f'{t.addr:04x}' for t in tags)} "
               f"{','.join(f'{b.addr:04x}' for b in s.fixed)}")
        done = is_done("T")
    else:
        cmd = f"mode track {rounds}"
        done = is_done("M", "idle")
    how = f"for {args.seconds:g} s" if rounds else "until Ctrl+C"
    say(f"\ntracking mode: {', '.join(t.name for t in tags)} against "
        f"{', '.join(b.name for b in s.fixed)}, {how}")
    if dim:
        cal = {"on": "with the calibration corrections", "off": "WITHOUT the calibration "
               "corrections", "both": "with and without the calibration corrections"}[args.cal]
        say(f"  positions in {DIM_NAME[dim]}, {cal}; fixed-board positions from {source}")
        if dim == 1:
            say("  (x runs from the hub towards the anchor; the tag's distance from that "
                "line does not affect x)")
    else:
        warn("no positions for the fixed boards, so only ranges are shown. Run `field` "
             "(field calibration), or give tape-measured positions: --anchor anchor=2.0")

    trackers = {v: {t.addr: Tracker(dim, args.tag_z, not args.no_ekf) for t in tags}
                for v in variants} if dim else {}
    pending: Dict[int, List[Range]] = {t.addr: [] for t in tags}
    last_print: Dict[int, float] = {}
    last_push: Dict[int, float] = {}
    rows: List[dict] = []
    csv_path = s.run_dir / "track.csv"
    f = open(csv_path, "w", newline="")
    w = csv.writer(f)
    w.writerow(["t", "cycle", "tag", "cal", "x", "y", "z", "ranges", "rms_m", "off_line_m",
                "method"])
    all_ranges: List[Range] = []
    state = {"period": period_ms / 1000.0, "cycles": 0}

    def on_msg(m: Message) -> None:
        if isinstance(m, Range) and m.init in pending:
            pending[m.init].append(m)
            all_ranges.append(m)
            return
        if isinstance(m, Simple) and m.kind == "A":
            state["period"] = int(m.fields[0]) / 1000.0
            return
        if not (isinstance(m, Simple) and m.kind == "K"):
            return
        cycle, tag = int(m.fields[0]), int(m.fields[1], 16)
        if tag not in pending:
            return
        rs = pending[tag]
        pending[tag] = []
        state["cycles"] += 1
        t_now = cycle * state["period"]
        show = t_now - last_print.get(tag, -1e9) >= args.every
        if not dim:
            if show and rs:
                last_print[tag] = t_now
                say(f"  {t_now:7.1f} s  {s.name(tag):<6} " +
                    "  ".join(f"{s.name(r.resp)} {r.m:.3f} m" for r in rs))
            return
        est: Dict[str, Tuple[Vec, str, float, float]] = {}
        for v in variants:
            used = [r for r in rs if r.resp in places[v]]
            anchors = [places[v][r.resp] for r in used]
            rng = [r.m + (correction_m(delays, r.init, r.resp) if v == "off" else 0.0)
                   for r in used]
            got = trackers[v][tag].step(t_now, anchors, rng)
            if got is None:
                continue
            est[v] = got
            pos, method, rms, off = got
            row = {"t": f"{t_now:.3f}", "cycle": cycle, "tag": s.name(tag), "cal": v,
                   "x": f"{pos[0]:.3f}", "y": f"{pos[1]:.3f}", "z": f"{pos[2]:.3f}",
                   "ranges": len(used), "rms_m": f"{rms:.3f}", "off_line_m": f"{off:.3f}",
                   "method": method}
            rows.append(row)
            w.writerow(row.values())
        if not est:
            return
        if show:
            last_print[tag] = t_now
            first = variants[0] if variants[0] in est else next(iter(est))
            pos, method, _, off = est[first]
            text = ("uncorrected " if first == "off" and args.cal == "both" else "") + \
                fmt_pos(pos, dim) + " m"
            if args.cal == "both" and "on" in est and "off" in est:
                d = math.dist(est["on"][0][:dim], est["off"][0][:dim])
                text += f"  | uncorrected {fmt_pos(est['off'][0], dim)} m (differs {d * 100:.1f} cm)"
            note = f"{len(rs)} ranges, {method}" + (off_line_note(off) if dim == 1 else "")
            say(f"  {t_now:7.1f} s  {s.name(tag):<6} {text}  ({note})")
        if args.push and "on" in est and time.time() - last_push.get(tag, 0) >= 0.5:
            last_push[tag] = time.time()
            p = est["on"][0]
            try:
                s.link.send(f"setpos {tag:04x} {int(p[0] * 1000)} {int(p[1] * 1000)} "
                            f"{int(p[2] * 1000)} 0")
            except LinkError:
                pass

    try:
        s.run(cmd, done, idle=5.0, on_msg=on_msg)
    except KeyboardInterrupt:
        say("stopping ...")
        s.stop_hub()
    finally:
        f.close()
        write_ranges(s, all_ranges, "track_ranges.csv")
    if dim:
        say(f"{len(rows)} positions from {state['cycles']} tag cycles written to {csv_path}")
    else:
        say(f"{len(all_ranges)} ranges from {state['cycles']} tag cycles written to "
            f"{s.run_dir / 'track_ranges.csv'}")
    return rows


# --------------------------------------------------------------------------
# log, idle and the console
# --------------------------------------------------------------------------

def stream(s: Session, cmd: Optional[str], seconds: float = 0.0, quiet_after: float = 2.0) -> int:
    """Send a hub command as typed and print its answer lines until it ends:
    @D or @T, @M idle after a mode ran, an error, `seconds` passed, the hub
    went quiet, or Ctrl+C (which also puts the hub back in idle).
    """
    s.link.drain()
    words = (cmd or "").split()
    running = words[:1] == ["mode"] and len(words) > 1 and words[1] != "idle"
    long_cmd = running or words[:1] in (["track"], ["ring"], ["pair"], ["scan"])
    try:
        if cmd:
            s.link.send(cmd)
        t0 = last = time.time()
        n = 0
        while True:
            now = time.time()
            if seconds and now - t0 > seconds:
                break
            if not s.link.alive:
                raise Abort(f"the {s.link.name} link to the hub was lost")
            line = s.link.read_line(0.2)
            if line is None:
                # A single-answer command is over when the hub goes quiet.
                if not seconds and now - last > (8.0 if long_cmd else quiet_after):
                    break
                continue
            m = parse_line(line)
            if m is None:
                continue
            last = time.time()
            n += 1
            if not s.verbose:
                say("  " + line[line.index("@"):].strip())
            if not isinstance(m, Simple):
                continue
            if m.kind == "E" or (m.kind == "M" and m.fields[:1] == ["idle"] and running):
                break
            if m.kind in ("D", "T") and not running:
                break
            if m.kind in ("I", "G", "C", "P", "M") and not long_cmd:
                break       # the one answer line of a short command
    except KeyboardInterrupt:
        say("stopping ...")
        s.stop_hub()
        return 0
    except LinkError as e:
        raise Abort(str(e))
    return n


def cmd_log(s: Session, args) -> None:
    n = stream(s, args.cmd, args.seconds)
    say(f"{n} lines logged to {s.run_dir / 'raw.log'}")


def cmd_idle(s: Session, args) -> None:
    s.stop_hub()
    f = s.hub_mode()
    say(f"hub mode: {f[0]}")


CONSOLE_HELP = """\
Commands of this program (each takes the options of `istcal.py <command> --help`):
  scan                 identify the boards (hub, anchors, tags) in range
  status               the hub's mode and what is calibrated
  track [...]          tracking mode: tag positions (Ctrl+C stops);
                       --cal on|off|both, --anchor NAME=x[,y[,z]], --seconds N
  bench [...]          bench calibration mode: antenna delays; --pos NAME=x[,y[,z]]
  field [...]          field calibration mode: positions of the hub and anchors
  ring [...]           range all pairs and print statistics
  idle                 put the hub back in idle
  verbose on|off       show every line to and from the hub
  help, quit

Anything else is sent to the hub as typed, and its answer lines are shown, e.g.
  mode track           start tracking (raw @R/@K lines; Ctrl+C stops)
  mode bench 20        20 all-pairs rounds     mode field 20     mode idle
  mode                 the current mode: @M <mode> <dimensions> <anchors> <tags>
  id   scan   timing   raw 1   pair <a> <b> <n>   setcal <addr> <delay>
"""


def cmd_console(s: Session, args, parser: argparse.ArgumentParser) -> None:
    """Interactive session on one connection: the commands of this program,
    and anything else goes to the hub as typed.
    """
    say(f"connected over {s.link.name}. Type `help` for the commands, `quit` to leave.")
    try:
        cmd_status(s, args)
    except Abort as e:
        print(f"error: {e}", file=sys.stderr)
    while s.link.alive:
        try:
            line = input("ist> ").strip()
        except EOFError:
            break
        except KeyboardInterrupt:
            say("")
            continue
        if not line:
            continue
        try:
            words = shlex.split(line)
        except ValueError as e:
            print(f"error: {e}", file=sys.stderr)
            continue
        word = words[0].lower()
        if word in ("quit", "exit", "q"):
            break
        if word in ("help", "?"):
            say(CONSOLE_HELP)
            continue
        if word == "verbose":
            s.set_verbose(words[1:2] != ["off"])
            say(f"verbose {'on' if s.verbose else 'off'}")
            continue
        try:
            if word in COMMANDS and word != "console":
                try:
                    sub = parser.parse_args(words)
                except SystemExit:      # argparse printed the problem
                    continue
                s.begin(sub.command)
                dispatch(s, sub, parser)
            else:
                stream(s, line[4:].strip() if word == "hub" else line)
        except Abort as e:
            print(f"error: {e}", file=sys.stderr)
        except KeyboardInterrupt:
            say("\ninterrupted: stopping the hub")
            s.stop_hub()
    if not s.link.alive:
        print(f"error: the {s.link.name} link to the hub was lost", file=sys.stderr)


# --------------------------------------------------------------------------
# entry point
# --------------------------------------------------------------------------

def open_link(args) -> Link:
    if args.sim:
        from .sim import SimHub, default_layout
        try:
            n = [int(v) for v in str(args.sim).split(",")]
            boards = (default_layout(anchors=n[0], tags=n[1], seed=args.seed) if len(n) == 2
                      else default_layout(n[0], seed=args.seed))
        except (ValueError, IndexError) as e:
            raise Abort(f"--sim {args.sim}: give the number of boards (3 or more), or "
                        f"anchors,tags such as 2,1 ({e})")
        return SimLink(SimHub(boards, seed=args.seed + 1, pace=not args.fast))
    try:
        if args.ble is not None:
            target = args.ble or "ist-hub"
            say(f"connecting to {target} over Bluetooth ...")
            link = BleLink(target)
            say(f"connected to {link.address} (MTU {link.mtu})")
            return link
        port = args.port or find_hub_port()
        if not port:
            raise Abort("no hub found on any serial port; give --port COMx, or use --ble "
                        "for Bluetooth")
        say(f"hub on {port}")
        return SerialLink(port)
    except LinkError as e:
        raise Abort(str(e))


COMMANDS = ("scan", "status", "track", "bench", "delay", "field", "layout", "ring", "idle",
            "log", "console", "all")


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="istcal.py", description=__doc__.split("\n")[0])
    link = p.add_mutually_exclusive_group()
    link.add_argument("--ble", nargs="?", const="", metavar="NAME",
                      help="connect to the hub over Bluetooth (name or address; default "
                           "ist-hub); needs bleak")
    link.add_argument("--port", help="the hub's USB serial port (default: find it)")
    link.add_argument("--sim", metavar="N", help="no hardware: simulate N boards, or "
                      "ANCHORS,TAGS (1,1 is 1D; 2,1 is 2D; 3,1 is 3D)")
    p.add_argument("-v", "--verbose", action="store_true",
                   help="show every line sent to and received from the hub")
    p.add_argument("--seed", type=int, default=1, help=argparse.SUPPRESS)
    p.add_argument("--fast", action="store_true", help=argparse.SUPPRESS)
    p.add_argument("--out", default="cal_out", help="output folder (default cal_out)")
    sub = p.add_subparsers(dest="command", required=True, metavar="command")

    def dim(sp):
        sp.add_argument("--dim", type=int, choices=(1, 2, 3),
                        help="dimensions to solve in (default: one per anchor, up to 3)")

    def ranging(sp):
        sp.add_argument("--rounds", type=int, default=50,
                        help="ranging rounds (each pair is ranged twice per round)")
        sp.add_argument("--data", action="append", metavar="CSV",
                        help="use ranges.csv from an earlier run instead of ranging; "
                             "repeat for several sessions (tags moved in between)")

    sub.add_parser("scan", help="identify the boards in range (always the first step)") \
        .add_argument("--rounds", type=int, default=3)
    sub.add_parser("status", help="the hub's mode, the boards and what is calibrated")

    t = sub.add_parser("track", help="tracking mode: follow the tags")
    t.add_argument("--seconds", type=float, default=0,
                   help="how long (default 0: until Ctrl+C)")
    t.add_argument("--cal", choices=("on", "off", "both"), default="on",
                   help="apply the calibration corrections, leave them out, or show both")
    t.add_argument("--anchor", action="append", metavar="NAME=X[,Y[,Z]]",
                   help="tape-measured position of a fixed board in metres, instead of the "
                        "field calibration (the hub is the origin unless given); repeat")
    dim(t)
    t.add_argument("--tags", nargs="+", metavar="NAME", help="only these tags")
    t.add_argument("--tag-z", type=float, default=0.0,
                   help="tag height in metres (2D: fixed; 3D: starting value)")
    t.add_argument("--no-ekf", action="store_true", help="independent fixes, no filter")
    t.add_argument("--every", type=float, default=1.0,
                   help="seconds between printed positions per tag (default 1; 0: all)")
    t.add_argument("--push", action="store_true",
                   help="send each tag its position (reported to nRF Cloud)")

    for d in (sub.add_parser("bench", aliases=["delay"],
                             help="bench calibration mode: each board's antenna delay"),):
        ranging(d)
        d.add_argument("--pos", action="append", metavar="NAME=X[,Y[,Z]]",
                       help="tape-measured position of a board on the bench in metres, "
                            "e.g. hub=0 anchor=2.0 tag=1.0 along a tape (repeat)")
        d.add_argument("--dist", action="append", metavar="A-B=M",
                       help="tape-measured distance, e.g. hub-anchor=2.000 (repeat)")
        d.add_argument("--prior-sigma", type=float, default=0.05,
                       help="trust in the factory delay, as range in metres (default 0.05)")
        dim(d)
        d.add_argument("--side", type=int, default=1, choices=(1, -1), help=argparse.SUPPRESS)
        d.add_argument("--dry-run", action="store_true", help="solve but store nothing")
        d.add_argument("--clear", action="store_true",
                       help="remove the stored delays (back to uncalibrated)")

    for lay in (sub.add_parser("field", aliases=["layout"],
                               help="field calibration mode: where the hub and anchors are"),):
        ranging(lay)
        dim(lay)
        lay.add_argument("--order", nargs="+", metavar="ANCHOR",
                         help="which anchors define the axes: first on +x, second on the "
                              "+y side, third above (default: by address)")
        lay.add_argument("--z", action="append", metavar="NAME=M",
                         help="measured height of a board (repeat)")
        lay.add_argument("--tag-z", type=float, default=0.0,
                         help="tag height in metres (2D: fixed; 3D: starting value)")
        lay.add_argument("--dist", action="append", metavar="A-B=M",
                         help="tape-measured distance to hold in the fit (repeat)")
        lay.add_argument("--side", type=int, default=1, choices=(1, -1),
                         help="mirror convention: second anchor on +y (default) or -y")
        lay.add_argument("--up", type=int, default=1, choices=(1, -1),
                         help="3D mirror convention: third anchor above (default) or below")
        lay.add_argument("--fixed-only", action="store_true",
                         help="range and use only the hub and anchors")
        lay.add_argument("--tags-on-line", action="store_true",
                         help="1D: the tags stand on the hub-anchor line, so use their ranges")
        lay.add_argument("--dry-run", action="store_true", help="solve but store nothing")
        lay.add_argument("--clear", action="store_true", help="remove the stored positions")

    r = sub.add_parser("ring", help="range every pair of boards and print statistics")
    r.add_argument("--rounds", type=int, default=50)
    r.add_argument("--boards", nargs="+", metavar="NAME")

    sub.add_parser("idle", help="stop the running mode")

    lg = sub.add_parser("log", help="send one hub command as typed and show its answer lines")
    lg.add_argument("--cmd", help="e.g. \"mode track\" or \"pair 1a2b 3c4d 100\"")
    lg.add_argument("--seconds", type=float, default=0,
                    help="stop after this long (default: when the command ends)")

    sub.add_parser("console", help="interactive: run commands on one connection and "
                                   "watch the hub's lines")

    a = sub.add_parser("all", help="scan, bench, field and track in one go")
    ranging(a)
    a.add_argument("--pos", action="append", metavar="NAME=X[,Y[,Z]]")
    a.add_argument("--dist", action="append", metavar="A-B=M")
    dim(a)
    a.add_argument("--seconds", type=float, default=10)
    return p


def sub_args(parser: argparse.ArgumentParser, command: str, **kw) -> argparse.Namespace:
    """The defaults of one command's options, with some overridden."""
    ns = parser.parse_args([command])
    for k, v in kw.items():
        setattr(ns, k, v)
    return ns


def dispatch(s: Session, args, parser: argparse.ArgumentParser) -> None:
    c = args.command
    if c == "scan":
        s.identify(args.rounds)
    elif c == "status":
        cmd_status(s, args)
    elif c == "ring":
        s.identify(quiet=True)
        boards = [s.board(n) for n in args.boards] if args.boards else s.roster
        print_stats(s, pair_stats(run_ring(s, boards, args.rounds)))
    elif c in ("bench", "delay"):
        cmd_bench(s, args)
    elif c in ("field", "layout"):
        cmd_field(s, args)
    elif c == "track":
        cmd_track(s, args)
    elif c == "idle":
        cmd_idle(s, args)
    elif c == "log":
        cmd_log(s, args)
    elif c == "console":
        cmd_console(s, args, parser)
    elif c == "all":
        say("== bench calibration ==")
        cmd_bench(s, sub_args(parser, "bench", rounds=args.rounds, data=args.data,
                              pos=args.pos, dist=args.dist, dim=args.dim))
        say("\n== field calibration ==")
        cmd_field(s, sub_args(parser, "field", rounds=args.rounds, dim=args.dim))
        say("\n== tracking ==")
        cmd_track(s, sub_args(parser, "track", seconds=args.seconds, dim=args.dim,
                              cal="both"))


def split_ble(argv: Sequence[str]) -> list:
    """`--ble console` means the default hub, not a hub named "console": argparse's optional
    value would swallow the command word, so spell a bare --ble as --ble= before it."""
    out = list(argv)
    for i, word in enumerate(out[:-1]):
        if word == "--ble" and out[i + 1] in COMMANDS:
            out[i] = "--ble="
    return out


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(split_ble(sys.argv[1:] if argv is None else argv))
    try:
        link = open_link(args)
    except Abort as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    s = Session(link, Path(args.out), args.command, args.verbose)
    try:
        dispatch(s, args, parser)
        say(f"\nlog and results: {s.run_dir}")
        return 0
    except Abort as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        s.stop_hub()
        print("interrupted", file=sys.stderr)
        return 130
    finally:
        s.close()
        link.close()
