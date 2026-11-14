"""The full host flow against the simulated hub: scan, delay calibration,
layout and tracking, with 3 boards (the minimum) and with 7."""
import argparse
import math
import statistics

import pytest

from ist import app
from ist.link import SimLink
from ist.protocol import M_PER_DTU
from ist.sim import SimHub, default_layout
from ist.solve import pair_stats


def session(tmp_path, n, cmd="test", seed=1):
    hub = SimHub(default_layout(n, seed=seed), seed=seed + 1)
    s = app.Session(SimLink(hub), tmp_path, cmd)
    return s, hub


def dists(s, hub):
    out = []
    names = [b.name for b in s.roster]
    for i, a in enumerate(names):
        for c in names[i + 1:]:
            d = hub.truth(s.board(a).addr, s.board(c).addr)
            out.append(f"{a}-{c}={d:.3f}")
    return out


def delay_args(**kw):
    base = dict(rounds=60, data=None, dist=None, prior_sigma=0.05, side=1, dry_run=False)
    base.update(kw)
    return argparse.Namespace(**base)


def layout_args(**kw):
    base = dict(rounds=60, data=None, fixed_only=False, dist=None, z=None, tag_z=0.0,
                side=1, dry_run=False)
    base.update(kw)
    return argparse.Namespace(**base)


@pytest.mark.parametrize("n", [3, 7])
def test_delay_calibration_with_tape(tmp_path, n):
    s, hub = session(tmp_path, n)
    app.cmd_scan_session(s)
    assert len(s.roster) == n
    app.cmd_delay(s, delay_args(dist=dists(s, hub)))
    # Every board's programmed delay is now within ~1.5 cm of range of the truth.
    for b in hub.boards:
        assert abs((b.true_delay - b.delay) * M_PER_DTU) < 0.015, b.role
    # And a fresh ring reads the true distances.
    st = pair_stats(app.run_ring(s, s.roster, 40))
    for (a, c), v in st.items():
        assert abs(v.mean - hub.truth(a, c)) < 0.02


def test_minimal_set_without_tape_attempts_and_warns(tmp_path, capsys):
    s, hub = session(tmp_path, 3)
    app.cmd_scan_session(s)
    app.cmd_delay(s, delay_args(dry_run=True))
    err = capsys.readouterr().err
    assert "links for" in err and "prior" in err


def test_layout_and_tracking(tmp_path):
    s, hub = session(tmp_path, 7)
    app.cmd_scan_session(s)
    app.cmd_delay(s, delay_args(dist=dists(s, hub)))
    pos = app.cmd_layout(s, layout_args())
    for b in s.fixed:
        sim_b = hub.by_addr[b.addr]
        assert math.dist(pos[b.name][:2], sim_b.pos[:2]) < 0.05, b.name
        assert b.has_pos                      # stored on the board
    rows = app.cmd_track(s, argparse.Namespace(seconds=5, tags=None, tag_z=0.0, side=1,
                                               no_ekf=False, push=True))
    assert rows
    errs = []
    for r in rows:
        tag = hub.by_addr[s.board(r["tag"]).addr]
        t = float(r["t"])
        p = tag.where(t)
        errs.append(math.dist((float(r["x"]), float(r["y"])), p[:2]))
    assert statistics.median(errs) < 0.10
    assert (tmp_path / "layout.json").exists() and list(tmp_path.glob("*/track.csv"))


def test_minimal_layout_and_tracking_two_fixed_boards(tmp_path):
    s, hub = session(tmp_path, 3)
    app.cmd_scan_session(s)
    app.cmd_delay(s, delay_args(dist=dists(s, hub)))
    pos = app.cmd_layout(s, layout_args())
    anchor = s.board("anchor")
    assert abs(pos["anchor"][0] - hub.by_addr[anchor.addr].pos[0]) < 0.05
    rows = app.cmd_track(s, argparse.Namespace(seconds=3, tags=None, tag_z=0.0, side=1,
                                               no_ekf=True, push=False))
    tag = hub.by_addr[s.board("tag").addr]
    errs = [math.dist((float(r["x"]), float(r["y"])), tag.where(float(r["t"]))[:2])
            for r in rows]
    assert statistics.median(errs) < 0.15


def test_cli_all_sim(tmp_path):
    assert app.main(["--sim", "4", "--out", str(tmp_path), "all", "--rounds", "20",
                     "--seconds", "2"]) == 0
