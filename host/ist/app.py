"""istcal commands: scan, ring, delay, layout, track, log, all.

Every run writes to cal_out/<time>-<command>/ (raw.log with every line and
command, plus CSV/JSON results) and keeps the latest roster, calibration and
layout in cal_out/ itself, so later steps find them.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import sys
import time
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

from .link import BleLink, Link, SerialLink, SimLink, find_hub_port
from .protocol import (ANT_DELAY_MAX, ANT_DELAY_MIN, M_PER_DTU, Board, Fail, Identity,
                       Message, Range, Simple, parse_line)
from .solve import (DelayResult, Ekf2D, Link as LayoutLink, PairStat, fix_2d, pair_stats,
                    solve_delays, solve_layout)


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
    def __init__(self, link: Link, out: Path, command: str) -> None:
        self.link = link
        self.out = out
        out.mkdir(parents=True, exist_ok=True)
        self.run_dir = out / f"{time.strftime('%Y%m%d-%H%M%S')}-{command}"
        self.run_dir.mkdir(parents=True, exist_ok=True)
        self._log = open(self.run_dir / "raw.log", "w", encoding="utf-8")
        link.log = self._log
        self.roster: List[Board] = []
        self.load_roster()

    def close(self) -> None:
        self.link.log = None
        self._log.close()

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
        raise Abort(f"unknown board '{key}'; known: {', '.join(b.name for b in self.roster)}")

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
    def fixed(self) -> List[Board]:
        return [b for b in self.roster if b.role == "hub"] + \
               sorted((b for b in self.roster if b.role == "anchor"), key=lambda b: b.name)

    @property
    def tags(self) -> List[Board]:
        return sorted((b for b in self.roster if b.role == "tag"), key=lambda b: b.name)

    def need_roster(self) -> None:
        if not self.roster:
            say("no roster yet: scanning first")
            cmd_scan_session(self, rounds=3)

    # ---- running hub commands ----

    def run(self, cmd: str, done: Callable[[Message], bool], idle: float = 5.0,
            on_msg: Optional[Callable[[Message], None]] = None) -> List[Message]:
        """Send one command and collect its @ messages until done(msg)."""
        self.link.drain()
        self.link.send(cmd)
        msgs: List[Message] = []
        last = time.time()
        while True:
            line = self.link.read_line(0.2)
            if line is None:
                if time.time() - last > idle:
                    raise Abort(f"no answer from the hub for {idle:.0f} s after '{cmd}'")
                continue
            msg = parse_line(line, time.time())
            if msg is None:
                continue
            last = time.time()
            if isinstance(msg, Simple) and msg.kind == "E":
                raise Abort(f"hub: {' '.join(msg.fields)} (command '{cmd}')")
            if isinstance(msg, Simple) and msg.kind == "W":
                warn("hub: " + " ".join(msg.fields))
            msgs.append(msg)
            if on_msg is not None:
                on_msg(msg)
            if done(msg):
                return msgs


def is_done(kind: str, first: Optional[str] = None) -> Callable[[Message], bool]:
    def f(m: Message) -> bool:
        return isinstance(m, Simple) and m.kind == kind and (first is None or
                                                              (m.fields[:1] == [first]))
    return f


# --------------------------------------------------------------------------
# scan
# --------------------------------------------------------------------------

def assign_names(boards: List[Board]) -> None:
    for role in ("anchor", "tag"):
        group = sorted((b for b in boards if b.role == role), key=lambda b: b.addr)
        for i, b in enumerate(group, 1):
            b.name = f"{role}{i}" if len(group) > 1 else role
    for b in boards:
        if b.role == "hub":
            b.name = "hub"


def cmd_scan_session(s: Session, rounds: int = 3) -> List[Board]:
    msgs = s.run(f"scan {rounds}", is_done("D", "scan"), idle=5.0)
    boards: Dict[int, Board] = {}
    for m in msgs:
        if isinstance(m, Board):
            boards[m.addr] = m
    s.roster = list(boards.values())
    assign_names(s.roster)
    s.save_roster()
    say(f"{len(s.roster)} boards:")
    say(f"  {'name':<9} {'addr':<5} {'role':<7} {'hardware id':<17} {'delay':>6} "
        f"{'factory':>7} {'cal_id':>9}  position (mm)")
    for b in sorted(s.roster, key=lambda b: ("hub", "anchor", "tag").index(b.role)
                    if b.role in ("hub", "anchor", "tag") else 3):
        fac = b.factory_delay
        pos = "%d %d %d" % b.pos_mm if b.has_pos else "-"
        say(f"  {b.name:<9} {b.addr:04x}  {b.role:<7} {b.hwid:<17} {b.delay:>6} "
            f"{fac if fac else '-':>7} {b.cal_id:>9}  {pos}")
    roles = [b.role for b in s.roster]
    if roles.count("hub") != 1 or "anchor" not in roles or "tag" not in roles:
        warn("the smallest working set is one hub, one anchor and one tag")
    hw = [b.hwid for b in s.roster]
    if len(set(hw)) != len(hw):
        warn("two boards report the same hardware ID")
    return s.roster


# --------------------------------------------------------------------------
# ring: all-to-all ranging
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
    from .protocol import Diag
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


def run_ring(s: Session, boards: Sequence[Board], rounds: int) -> List[Range]:
    if len(boards) < 2:
        raise Abort("ranging needs at least two boards")
    lst = ",".join(f"{b.addr:04x}" for b in boards)
    n = len(boards)
    say(f"ranging all pairs of {n} boards ({', '.join(b.name for b in boards)}), "
        f"{rounds} rounds ...")
    t0 = time.time()
    msgs = s.run(f"ring {rounds} {lst}", is_done("D", "ring"), idle=8.0)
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


def print_stats(s: Session, stats: Dict[Tuple[int, int], PairStat]) -> None:
    say(f"  {'pair':<20} {'n':>5} {'mean (m)':>9} {'std (cm)':>9} {'rx-fp dB':>9}")
    for (a, b), st in sorted(stats.items(), key=lambda kv: (s.name(kv[0][0]), s.name(kv[0][1]))):
        flag = "  multipath?" if (st.std == st.std and st.std > 0.10) or st.nlos_db > 10 else ""
        say(f"  {s.name(a) + '-' + s.name(b):<20} {st.n:>5} {st.mean:>9.3f} "
            f"{st.std * 100:>9.1f} {st.nlos_db:>9.1f}{flag}")


# --------------------------------------------------------------------------
# delay: antenna-delay calibration
# --------------------------------------------------------------------------

def parse_dists(s: Session, items: Sequence[str]) -> Dict[Tuple[int, int], float]:
    out = {}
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


def load_ranges(s: Session, args, boards: Sequence[Board]) -> List[List[Range]]:
    """One list of ranges per session: --data files, or a new ring."""
    if args.data:
        sessions = [read_ranges(Path(p)) for p in args.data]
        say(f"using {sum(len(x) for x in sessions)} ranges from {len(sessions)} file(s)")
        return sessions
    return [run_ring(s, boards, args.rounds)]


def apply_delays(s: Session, new: Dict[int, int]) -> None:
    cal_id = int(time.strftime("%Y%m%d"))
    for addr, d in new.items():
        b = next(x for x in s.roster if x.addr == addr)
        msgs = s.run(f"setcal {addr:04x} {d} {cal_id}", is_done("C"), idle=3.0)
        res = [m for m in msgs if isinstance(m, Simple) and m.kind == "C"][-1].fields
        rc, in_use = int(res[1]), int(res[2])
        if rc != 0:
            warn(f"{b.name}: storing the delay failed ({rc})")
        else:
            b.delay, b.cal_id = in_use, cal_id
            say(f"  {b.name}: stored {in_use} (cal_id {cal_id})")
    s.save_roster()


def cmd_delay(s: Session, args) -> Optional[DelayResult]:
    s.need_roster()
    boards = s.roster
    known = parse_dists(s, args.dist)
    sessions = load_ranges(s, args, boards)
    prior = priors(boards, args.prior_sigma)
    pooled = pair_stats([r for sess in sessions for r in sess])
    print_stats(s, pooled)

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
                 "keep their factory delay. Measure the three sides of the hub-anchor-tag "
                 "triangle for an exact solve.")
    else:
        say("\nno --dist given: self-calibration of delays and layout together")
        lay = solve_layout(session_links(s, sessions), [b.addr for b in s.fixed],
                           {}, estimate_delays=True, prior=prior, side=args.side)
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
        say("\nstoring the new delays:")
        apply_delays(s, new)
        say("check with: istcal.py ring  (pair means should now match the true distances)")
    return None


def session_links(s: Session, sessions: List[List[Range]]) -> List[LayoutLink]:
    """Links for the layout solver. Fixed boards keep one position across
    sessions; a tag gets a new position in each session (it may have moved).
    """
    roles = {b.addr: b.role for b in s.roster}
    links = []
    for k, sess in enumerate(sessions):
        for (a, c), st in pair_stats(sess).items():
            ka = a if roles.get(a) != "tag" else (k, a)
            kc = c if roles.get(c) != "tag" else (k, c)
            links.append(LayoutLink(ka, kc, a, c, st.mean, st.var_mean + 0.02 ** 2))
    return links


# --------------------------------------------------------------------------
# layout: fixed-board positions
# --------------------------------------------------------------------------

def parse_heights(s: Session, items: Sequence[str]) -> Dict[int, float]:
    out = {}
    for it in items or []:
        try:
            name, val = it.split("=")
            out[s.board(name).addr] = float(val)
        except ValueError:
            raise Abort(f"--z '{it}': expected name=metres")
    return out


def cmd_layout(s: Session, args) -> Dict[str, Tuple[float, float, float]]:
    s.need_roster()
    fixed = s.fixed
    if len(fixed) < 2:
        raise Abort("layout needs the hub and at least one anchor")
    boards = fixed if args.fixed_only else s.roster
    sessions = load_ranges(s, args, boards)
    print_stats(s, pair_stats([r for sess in sessions for r in sess]))
    heights = parse_heights(s, args.z)
    links = session_links(s, sessions)
    hz = {}
    for ln in links:
        for key, addr in ((ln.a, ln.ba), (ln.b, ln.bb)):
            role = next((b.role for b in s.roster if b.addr == addr), "tag")
            hz[key] = heights.get(addr, args.tag_z if role == "tag" else 0.0)
    known = parse_dists(s, args.dist)
    lay = solve_layout(links, [b.addr for b in fixed], hz, known=known, side=args.side)
    for note in lay.notes:
        warn(note)
    say(f"\nlayout: rms {lay.rms * 100:.1f} cm over {lay.links} links "
        f"({lay.spare:+d} spare); hub at the origin, {fixed[1].name} on +x")
    if len(fixed) == 2:
        say("  (with one anchor the layout is a line; tags are placed on the +y side, "
            "use --side -1 for the other)")
    worst = sorted(lay.residual, key=lambda r: -abs(r[2]))[:3]
    for a, b, e in worst:
        def nm(k):
            return s.name(k if isinstance(k, int) else k[1])
        say(f"  residual {nm(a)}-{nm(b)}: {e * 100:+.1f} cm")
    out: Dict[str, Tuple[float, float, float]] = {}
    say(f"\n  {'board':<9} {'x (m)':>8} {'y (m)':>8} {'z (m)':>8}")
    for b in fixed:
        x, y, z = lay.pos[b.addr]
        out[b.name] = (x, y, z)
        say(f"  {b.name:<9} {x:>8.3f} {y:>8.3f} {z:>8.3f}")
    data = {"time": time.strftime("%Y-%m-%d %H:%M:%S"), "rms_m": lay.rms,
            "boards": {n: {"addr": f"{s.board(n).addr:04x}", "pos_m": list(p)}
                       for n, p in out.items()}}
    for p in (s.run_dir / "layout.json", s.out / "layout.json"):
        p.write_text(json.dumps(data, indent=2))
    if args.dry_run:
        say("\n--dry-run: positions not stored on the boards")
        return out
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

def anchor_positions(s: Session) -> Dict[int, Tuple[float, float, float]]:
    pos: Dict[int, Tuple[float, float, float]] = {}
    p = s.out / "layout.json"
    if p.exists():
        for d in json.loads(p.read_text())["boards"].values():
            pos[int(d["addr"], 16)] = tuple(d["pos_m"])
    for b in s.fixed:
        if b.addr not in pos and b.has_pos:
            pos[b.addr] = tuple(v / 1000.0 for v in b.pos_mm)
    return pos


def cmd_track(s: Session, args) -> List[dict]:
    s.need_roster()
    pos = anchor_positions(s)
    fixed = [b for b in s.fixed if b.addr in pos]
    if len(fixed) < 2:
        raise Abort("no anchor positions: run `istcal.py layout` first")
    tags = [s.board(t) for t in args.tags] if args.tags else s.tags
    if not tags:
        raise Abort("no tags in the roster")
    period = s.run("timing", is_done("G"), idle=3.0)[-1].fields
    period_ms = int(period[3])
    rounds = max(1, math.ceil(args.seconds * 1000 / period_ms))
    cmd = (f"track {rounds} {','.join(f'{t.addr:04x}' for t in tags)} "
           f"{','.join(f'{b.addr:04x}' for b in fixed)}")
    say(f"tracking {', '.join(t.name for t in tags)} against "
        f"{', '.join(b.name for b in fixed)} for {args.seconds:g} s ...")

    pending: Dict[int, List[Range]] = {t.addr: [] for t in tags}
    ekf: Dict[int, Ekf2D] = {}
    last_t: Dict[int, float] = {}
    prev: Dict[int, Tuple[float, float]] = {}
    last_print: Dict[int, float] = {}
    last_push: Dict[int, float] = {}
    rows: List[dict] = []
    csv_path = s.run_dir / "track.csv"
    f = open(csv_path, "w", newline="")
    w = csv.writer(f)
    w.writerow(["t", "cycle", "tag", "x", "y", "ranges", "rms_m", "method"])
    all_ranges: List[Range] = []
    state = {"period": period_ms / 1000.0}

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
        rs = [r for r in pending.get(tag, []) if r.resp in pos]
        pending[tag] = []
        z = args.tag_z
        t_now = cycle * state["period"]
        est = None
        method = "-"
        if not args.no_ekf and tag in ekf:
            k = ekf[tag]
            k.predict(t_now - last_t[tag])
            used = sum(k.update(pos[r.resp], r.m, z) for r in rs)
            est = (k.s[0], k.s[1], float("nan"))
            method = f"ekf {used}/{len(rs)}"
            if k.rejected > 6:
                del ekf[tag]
        if est is None:
            fix = fix_2d([pos[r.resp] for r in rs], [r.m for r in rs], z, prev.get(tag),
                         args.side)
            if fix is not None:
                est, method = fix, "fix"
                if not args.no_ekf:
                    ekf[tag] = Ekf2D(fix[0], fix[1])
        last_t[tag] = t_now
        if est is None:
            return
        prev[tag] = (est[0], est[1])
        row = {"t": f"{t_now:.3f}", "cycle": cycle, "tag": s.name(tag), "x": f"{est[0]:.3f}",
               "y": f"{est[1]:.3f}", "ranges": len(rs), "rms_m": f"{est[2]:.3f}",
               "method": method}
        rows.append(row)
        w.writerow(row.values())
        if t_now - last_print.get(tag, -9) >= 1.0:
            last_print[tag] = t_now
            say(f"  {t_now:7.1f} s  {s.name(tag):<6} x {est[0]:7.3f}  y {est[1]:7.3f}  "
                f"({len(rs)} ranges, {method})")
        if args.push and time.time() - last_push.get(tag, 0) >= 0.5:
            last_push[tag] = time.time()
            s.link.send(f"setpos {tag:04x} {int(est[0] * 1000)} {int(est[1] * 1000)} "
                        f"{int(z * 1000)} 0")

    try:
        s.run(cmd, is_done("T"), idle=5.0, on_msg=on_msg)
    except KeyboardInterrupt:
        say("stopping ...")
        s.link.send("stop")
    finally:
        f.close()
        write_ranges(s, all_ranges, "track_ranges.csv")
    say(f"{len(rows)} positions written to {csv_path}")
    return rows


# --------------------------------------------------------------------------
# log
# --------------------------------------------------------------------------

def cmd_log(s: Session, args) -> None:
    s.link.drain()
    if args.cmd:
        s.link.send(args.cmd)
    end = time.time() + args.seconds
    n = 0
    try:
        while time.time() < end:
            line = s.link.read_line(0.2)
            if line is None:
                continue
            m = parse_line(line)
            if m is not None:
                n += 1
                say(line.strip())
                if isinstance(m, Simple) and m.kind in ("D", "T") and args.cmd:
                    break
    except KeyboardInterrupt:
        s.link.send("stop")
    say(f"{n} lines logged to {s.run_dir / 'raw.log'}")


# --------------------------------------------------------------------------
# entry point
# --------------------------------------------------------------------------

def open_link(args) -> Link:
    if args.sim:
        from .sim import SimHub, default_layout
        return SimLink(SimHub(default_layout(args.sim, seed=args.seed), seed=args.seed + 1))
    if args.ble is not None:
        return BleLink(args.ble or "ist-hub")
    port = args.port or find_hub_port()
    if not port:
        raise Abort("no hub found on any serial port; give --port COMx, or --ble")
    say(f"hub on {port}")
    return SerialLink(port)


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="istcal.py", description=__doc__.split("\n")[0])
    link = p.add_mutually_exclusive_group()
    link.add_argument("--port", help="the hub's serial port (default: find it)")
    link.add_argument("--ble", nargs="?", const="", metavar="NAME",
                      help="use Bluetooth instead (default name ist-hub); needs bleak")
    link.add_argument("--sim", type=int, metavar="N",
                      help="no hardware: simulate N boards (hub, anchors, tags)")
    p.add_argument("--seed", type=int, default=1, help=argparse.SUPPRESS)
    p.add_argument("--out", default="cal_out", help="output folder (default cal_out)")
    sub = p.add_subparsers(dest="command", required=True)

    sub.add_parser("scan", help="find the boards; writes the roster") \
        .add_argument("--rounds", type=int, default=3)

    def ranging(sp):
        sp.add_argument("--rounds", type=int, default=50,
                        help="all-pairs rounds (each pair is ranged twice per round)")
        sp.add_argument("--data", action="append", metavar="CSV",
                        help="use ranges.csv from an earlier run instead of ranging; "
                             "repeat for several sessions (tags moved in between)")

    r = sub.add_parser("ring", help="range every pair of boards and print statistics")
    r.add_argument("--rounds", type=int, default=50)
    r.add_argument("--boards", nargs="+", metavar="NAME")

    d = sub.add_parser("delay", help="antenna-delay calibration; stores the new delays")
    ranging(d)
    d.add_argument("--dist", action="append", metavar="A-B=M",
                   help="tape-measured distance, e.g. hub-anchor=2.000 (repeat)")
    d.add_argument("--prior-sigma", type=float, default=0.05,
                   help="trust in the factory delay, as range in metres (default 0.05)")
    d.add_argument("--side", type=int, default=1, choices=(1, -1))
    d.add_argument("--dry-run", action="store_true")

    lay = sub.add_parser("layout", help="solve and store the hub/anchor positions")
    ranging(lay)
    lay.add_argument("--fixed-only", action="store_true",
                     help="range only hub and anchors (tags otherwise add links)")
    lay.add_argument("--dist", action="append", metavar="A-B=M",
                     help="tape-measured distance to pin the scale (repeat)")
    lay.add_argument("--z", action="append", metavar="NAME=M", help="board height (repeat)")
    lay.add_argument("--tag-z", type=float, default=0.0, help="tag height (default 0)")
    lay.add_argument("--side", type=int, default=1, choices=(1, -1),
                     help="mirror convention: second anchor (or tags) on +y or -y")
    lay.add_argument("--dry-run", action="store_true")

    t = sub.add_parser("track", help="track the tags and log their positions")
    t.add_argument("--seconds", type=float, default=30)
    t.add_argument("--tags", nargs="+", metavar="NAME")
    t.add_argument("--tag-z", type=float, default=0.0)
    t.add_argument("--side", type=int, default=1, choices=(1, -1),
                   help="with two fixed boards: which side of the hub-anchor line")
    t.add_argument("--no-ekf", action="store_true", help="independent fixes, no filter")
    t.add_argument("--push", action="store_true",
                   help="send each tag its position (reported to nRF Cloud)")

    lg = sub.add_parser("log", help="send a raw hub command and log the answers")
    lg.add_argument("--cmd", help="e.g. \"pair 1a2b 3c4d 100\"")
    lg.add_argument("--seconds", type=float, default=10)

    a = sub.add_parser("all", help="scan, delay, layout and track in one go")
    ranging(a)
    a.add_argument("--dist", action="append", metavar="A-B=M")
    a.add_argument("--seconds", type=float, default=10)
    return p


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        link = open_link(args)
    except Abort as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    s = Session(link, Path(args.out), args.command)
    try:
        if args.command == "scan":
            cmd_scan_session(s, args.rounds)
        elif args.command == "ring":
            s.need_roster()
            boards = [s.board(n) for n in args.boards] if args.boards else s.roster
            print_stats(s, pair_stats(run_ring(s, boards, args.rounds)))
        elif args.command == "delay":
            cmd_delay(s, args)
        elif args.command == "layout":
            cmd_layout(s, args)
        elif args.command == "track":
            cmd_track(s, args)
        elif args.command == "log":
            cmd_log(s, args)
        elif args.command == "all":
            cmd_scan_session(s, 3)
            ns = argparse.Namespace(rounds=args.rounds, data=args.data, dist=args.dist,
                                    prior_sigma=0.05, side=1, dry_run=False)
            say("\n== delay ==")
            cmd_delay(s, ns)
            say("\n== layout ==")
            cmd_layout(s, argparse.Namespace(rounds=args.rounds, data=None, fixed_only=False,
                                             dist=args.dist, z=None, tag_z=0.0, side=1,
                                             dry_run=False))
            say("\n== track ==")
            cmd_track(s, argparse.Namespace(seconds=args.seconds, tags=None, tag_z=0.0,
                                            side=1, no_ekf=False, push=False))
        say(f"\nlog and results: {s.run_dir}")
        return 0
    except Abort as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    finally:
        s.close()
        link.close()
