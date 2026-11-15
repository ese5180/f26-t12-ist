"""The full host flow against the simulated hub: identify, bench calibration,
field calibration and tracking, in one, two and three dimensions (the hub
with one, two and three anchors)."""
import builtins
import math
import statistics

import pytest

from ist import app
from ist.link import SimLink
from ist.protocol import ANT_DELAY_NOMINAL, M_PER_DTU, Simple, parse_line
from ist.sim import SimHub, default_layout
from ist.solve import pair_stats

PARSER = app.build_parser()


def session(tmp_path, anchors, tags, cmd="test", seed=1):
    hub = SimHub(default_layout(anchors=anchors, tags=tags, seed=seed), seed=seed + 1)
    s = app.Session(SimLink(hub), tmp_path, cmd)
    return s, hub


def args(command, **kw):
    return app.sub_args(PARSER, command, **kw)


def tape(s, hub):
    """A tape-measured distance for every pair of boards."""
    out = []
    names = [b.name for b in s.roster]
    for i, a in enumerate(names):
        for c in names[i + 1:]:
            d = hub.truth(s.board(a).addr, s.board(c).addr)
            out.append(f"{a}-{c}={d:.3f}")
    return out


def bench_with_tape(s, hub, **kw):
    s.identify(quiet=True)
    return app.cmd_bench(s, args("bench", rounds=60, dist=tape(s, hub), **kw))


def truth(hub, board, t=None):
    """A board's true position in the layout frame (the hub is the origin)."""
    p, o = board.where(t), hub.hub.pos
    return (p[0] - o[0], p[1] - o[1], p[2] - o[2])


def track_errors(s, hub, rows, dim, cal="on"):
    errs = []
    for r in rows:
        if r["cal"] != cal:
            continue
        tag = hub.by_addr[s.board(r["tag"]).addr]
        p = truth(hub, tag, float(r["t"]))
        est = (float(r["x"]), float(r["y"]), float(r["z"]))
        errs.append(math.dist(est[:dim], p[:dim]))
    return errs


# ---- identification ----

def test_scan_identifies_and_reports_the_dimension(tmp_path, capsys):
    for anchors, text in ((1, "1D"), (2, "2D"), (3, "3D"), (5, "3D")):
        s, hub = session(tmp_path / str(anchors), anchors, 1)
        s.identify()
        assert len(s.roster) == anchors + 2
        assert f"tracking in {text}" in capsys.readouterr().out
        assert app.pick_dim(s, None) == min(anchors, 3)
        assert s.hub_mode() == ["idle", str(min(anchors, 3)), str(anchors), "1"]


def test_hub_refuses_boards_it_has_not_identified(tmp_path):
    s, hub = session(tmp_path, 2, 1)
    # Before any scan the hub knows nobody.
    for mode in ("track", "bench", "field"):
        with pytest.raises(app.Abort, match="too few identified boards"):
            s.run(f"mode {mode} 5", app.is_done("M", "idle"))
    stranger = hub.boards[2]                        # an anchor that stays silent
    hub.silent.add(stranger.addr)
    s.identify(quiet=True)
    assert stranger.addr not in {b.addr for b in s.roster}
    me = hub.hub.addr
    for cmd in (f"pair {me:04x} {stranger.addr:04x} 3", f"ring 2 {me:04x},{stranger.addr:04x}",
                f"setcal {stranger.addr:04x} 16450 1", f"setpos {stranger.addr:04x} 1 2 3 1"):
        with pytest.raises(app.Abort, match="not identified"):
            s.run(cmd, app.is_done("D"))
    # With one anchor left the system is one-dimensional.
    assert s.hub_mode()[:2] == ["idle", "1"]
    hub.silent.clear()
    s.identify(quiet=True)
    assert s.hub_mode()[:2] == ["idle", "2"]


def test_identify_stops_a_mode_left_running(tmp_path, capsys):
    s, hub = session(tmp_path, 1, 1)
    s.identify(quiet=True)
    s.link.send("mode track")                       # left running, e.g. by a crashed session
    assert s.link.read_line(0) is not None
    s.identify(quiet=True)
    assert "busy" in capsys.readouterr().out and hub.mode == "idle"


# ---- bench calibration ----

@pytest.mark.parametrize("anchors,tags", [(1, 1), (3, 3)])
def test_bench_calibration_with_tape(tmp_path, anchors, tags):
    s, hub = session(tmp_path, anchors, tags)
    bench_with_tape(s, hub)
    # Every board's programmed delay is now within ~1.5 cm of range of the truth.
    for b in hub.boards:
        assert abs((b.true_delay - b.delay) * M_PER_DTU) < 0.015, b.role
    # And a fresh ring reads the true distances.
    st = pair_stats(app.run_ring(s, s.roster, 40))
    for (a, c), v in st.items():
        assert abs(v.mean - hub.truth(a, c)) < 0.02


def test_bench_calibration_from_positions_along_a_tape(tmp_path):
    s, hub = session(tmp_path, 1, 1)
    s.identify(quiet=True)
    pos = [f"{b.name}={hub.by_addr[b.addr].pos[0]:.3f}" for b in s.roster]
    res = app.cmd_bench(s, args("bench", rounds=60, pos=pos))
    assert res.spare == 0
    for b in hub.boards:
        assert abs((b.true_delay - b.delay) * M_PER_DTU) < 0.015, b.role


def test_bench_without_tape_attempts_and_warns(tmp_path, capsys):
    s, hub = session(tmp_path, 1, 1)
    app.cmd_bench(s, args("bench", dry_run=True))
    err = capsys.readouterr().err
    assert "links for" in err and "prior" in err
    assert all(b.delay == ANT_DELAY_NOMINAL for b in hub.boards)    # --dry-run stores nothing


def test_bench_clear_goes_back_to_uncalibrated(tmp_path):
    s, hub = session(tmp_path, 1, 1)
    bench_with_tape(s, hub)
    assert all(b.cal_id for b in s.roster)
    app.cmd_bench(s, args("bench", clear=True))
    assert all(b.delay == ANT_DELAY_NOMINAL and b.cal_id == 0 for b in hub.boards)
    assert not app.calibrated(s)


# ---- field calibration and tracking, per dimension ----

@pytest.mark.parametrize("anchors,tags,dim", [(1, 1, 1), (2, 2, 2), (3, 2, 3), (4, 1, 3)])
def test_field_calibration_and_tracking(tmp_path, anchors, tags, dim):
    s, hub = session(tmp_path, anchors, tags)
    bench_with_tape(s, hub)
    pos = app.cmd_field(s, args("field", rounds=60))
    for b in s.fixed:
        assert math.dist(pos[b.name], truth(hub, hub.by_addr[b.addr])) < 0.06, b.name
        assert b.has_pos                      # stored on the board
    lay = app.load_layout(s)
    assert lay["dim"] == dim
    rows = app.cmd_track(s, args("track", seconds=5, push=True))
    assert len(rows) > 40 * tags
    errs = track_errors(s, hub, rows, dim)
    assert statistics.median(errs) < (0.10 if dim < 3 else 0.15)
    assert list(tmp_path.glob("*/track.csv")) and list(tmp_path.glob("*/track_ranges.csv"))
    assert hub.mode == "idle"


def test_one_dimension_ignores_a_tag_beside_the_line(tmp_path):
    s, hub = session(tmp_path, 1, 1)
    tag = hub.boards[2]
    tag.pos = (1.5, 0.9, 1.0)                 # 90 cm beside the hub-anchor line
    tag.motion = (2.0, 0.9, 1.0, 0.0, 0.7)    # and moving parallel to it
    bench_with_tape(s, hub)
    pos = app.cmd_field(s, args("field", rounds=40))
    assert abs(pos["anchor"][0] - 4.0) < 0.03          # not stretched by the tag
    rows = app.cmd_track(s, args("track", seconds=4))
    errs = [abs(float(r["x"]) - tag.where(float(r["t"]))[0]) for r in rows]
    assert statistics.median(errs) < 0.08
    assert all(float(r["y"]) == 0 and float(r["z"]) == 0 for r in rows)


def test_forced_lower_dimension_with_boards_in_one_plane(tmp_path, capsys):
    s, hub = session(tmp_path, 3, 1)
    hub.boards[3].pos = (0.0, 3.0, 1.0)       # third anchor level with the others
    hub.boards[4].pos = (1.2, 1.0, 1.0)
    bench_with_tape(s, hub)
    app.cmd_field(s, args("field", rounds=40, dry_run=True))
    assert "in one plane" in capsys.readouterr().err
    pos = app.cmd_field(s, args("field", rounds=40, dim=2))
    assert app.load_layout(s)["dim"] == 2
    for b in s.fixed:
        assert math.dist(pos[b.name][:2], hub.by_addr[b.addr].pos[:2]) < 0.05
    rows = app.cmd_track(s, args("track", seconds=3))
    assert statistics.median(track_errors(s, hub, rows, 2)) < 0.10
    with pytest.raises(app.Abort, match="--dim 3 needs 3 anchors"):
        s2, _ = session(tmp_path / "b", 2, 1)
        app.cmd_field(s2, args("field", dim=3))


def test_field_order_picks_the_axes(tmp_path):
    s, hub = session(tmp_path, 2, 1)
    bench_with_tape(s, hub)
    pos = app.cmd_field(s, args("field", rounds=40, order=["anchor2"], dry_run=True))
    assert abs(pos["anchor2"][1]) < 1e-9 and abs(pos["anchor2"][0] - 5.0) < 0.05
    assert pos["anchor1"][1] > 0


# ---- tracking with and without calibration ----

def test_tracking_mode_works_before_any_calibration(tmp_path, capsys):
    s, hub = session(tmp_path, 1, 1)
    rows = app.cmd_track(s, args("track", seconds=2))
    assert rows == []                                       # no positions yet ...
    assert "only ranges are shown" in capsys.readouterr().err
    ranges = (list(tmp_path.glob("*/track_ranges.csv"))[0]).read_text().splitlines()
    assert len(ranges) > 30                                 # ... but the tracking ran
    # A tape-measured anchor position is enough for positions.
    rows = app.cmd_track(s, args("track", seconds=3, anchor=["anchor=4.0"]))
    errs = track_errors(s, hub, rows, 1)
    assert errs and statistics.median(errs) < 0.30          # uncalibrated: decimetres


def test_tracking_with_and_without_corrections(tmp_path, capsys):
    s, hub = session(tmp_path, 2, 1)
    bench_with_tape(s, hub)
    app.cmd_field(s, args("field", rounds=60))
    assert "would differ by up to" in capsys.readouterr().out
    rows = app.cmd_track(s, args("track", seconds=5, cal="both"))
    on = statistics.median(track_errors(s, hub, rows, 2, "on"))
    off = statistics.median(track_errors(s, hub, rows, 2, "off"))
    assert on < 0.10 < off
    assert "uncorrected" in capsys.readouterr().out
    rows = app.cmd_track(s, args("track", seconds=3, cal="off"))
    assert {r["cal"] for r in rows} == {"off"}

    # "off" is what a system that was never bench-calibrated measures: the
    # same boards, field-calibrated and tracked with their nominal delays.
    s2, hub2 = session(tmp_path / "uncalibrated", 2, 1)
    app.cmd_field(s2, args("field", rounds=60))
    rows2 = app.cmd_track(s2, args("track", seconds=5))
    never = statistics.median(track_errors(s2, hub2, rows2, 2, "on"))
    assert abs(never - off) < 0.08


def test_correction_is_the_stored_delay_against_nominal():
    delays = {1: ANT_DELAY_NOMINAL + 10, 2: ANT_DELAY_NOMINAL - 4}
    assert abs(app.correction_m(delays, 1, 2) - 6 * M_PER_DTU) < 1e-12
    assert app.correction_m(delays, 3, 4) == 0.0            # unknown boards: nominal


def test_field_again_is_asked_for_after_a_new_bench_calibration(tmp_path, capsys):
    s, hub = session(tmp_path, 1, 1)
    app.cmd_field(s, args("field", rounds=30))
    bench_with_tape(s, hub)
    assert "run `field` again" in capsys.readouterr().out
    app.cmd_track(s, args("track", seconds=1))
    assert "delays changed since the field calibration" in capsys.readouterr().err


def test_field_clear_removes_positions(tmp_path):
    s, hub = session(tmp_path, 1, 1)
    app.cmd_field(s, args("field", rounds=30))
    assert hub.boards[1].stored is not None
    app.cmd_field(s, args("field", clear=True))
    assert hub.boards[1].stored is None and app.load_layout(s) is None


def test_tracking_selected_tags_only(tmp_path):
    s, hub = session(tmp_path, 2, 2)
    bench_with_tape(s, hub)
    app.cmd_field(s, args("field", rounds=40))
    rows = app.cmd_track(s, args("track", seconds=2, tags=["tag2"]))
    assert rows and {r["tag"] for r in rows} == {"tag2"}


# ---- modes, raw commands and the console ----

def lines(s):
    out = []
    while True:
        line = s.link.read_line(0)
        if line is None:
            return out
        out.append(parse_line(line))


def test_mode_switching_ends_the_running_mode(tmp_path):
    s, hub = session(tmp_path, 1, 1)
    s.identify(quiet=True)
    s.link.send("mode track")
    first = [s.link.read_line(0) for _ in range(6)]
    assert first[0].startswith("@M track 1 1 1") and hub.mode == "track"
    s.link.send("mode")                               # a query does not disturb it
    s.link.send("scan")                               # anything else is refused
    s.link.send("mode bench 3")                       # a new mode replaces it
    got = lines(s)
    kinds = [(m.kind, m.fields[0]) for m in got if isinstance(m, Simple) and m.kind in "METD"]
    assert ("M", "track") in kinds and ("E", "busy") in kinds
    assert kinds.index(("M", "idle")) < kinds.index(("M", "bench"))
    assert kinds[-2:] == [("D", "ring"), ("M", "idle")] and hub.mode == "idle"


def test_stream_shows_a_raw_hub_command(tmp_path, capsys):
    s, hub = session(tmp_path, 2, 1)
    s.identify(quiet=True)
    capsys.readouterr()
    n = app.stream(s, "mode field 2")
    out = capsys.readouterr().out
    assert n > 10 and "@M field 2 2 1" in out and "@D field" in out and "@M idle" in out
    assert app.stream(s, "mode") == 1
    app.stream(s, "pair 1 2 3")
    assert "@E" in capsys.readouterr().out


def test_verbose_echoes_every_line(tmp_path, capsys):
    s, hub = session(tmp_path, 1, 1)
    s.set_verbose(True)
    s.identify(quiet=True)
    out = capsys.readouterr().out
    assert "hub > scan 3" in out and "hub @N" in out and "hub @D scan 3" in out


def test_console_runs_commands_on_one_connection(tmp_path, monkeypatch, capsys):
    s, hub = session(tmp_path, 1, 1, cmd="console")
    typed = iter(["help", "scan", "mode", "bench --rounds 20 --pos hub=0 --pos anchor=4 "
                  "--pos tag=1.2", "field --rounds 20", "track --seconds 1 --cal both",
                  "track --bogus", "mode field 2", "nonsense", "idle", "quit"])
    monkeypatch.setattr(builtins, "input", lambda prompt="": next(typed))
    app.cmd_console(s, args("console"), PARSER)
    out, err = capsys.readouterr()
    assert "tracking in 1D" in out and "@M idle 1 1 1" in out
    assert "bench calibration mode" in out and "field calibration in 1D" in out
    assert "uncorrected" in out and "@D field" in out
    assert "unknown command" in out and "hub mode: idle" in out
    assert len(list(tmp_path.glob("*-track"))) == 1 and list(tmp_path.glob("*-bench"))


@pytest.mark.parametrize("spec", ["3", "1,1", "2,1", "3,1"])
def test_cli_all_sim(tmp_path, spec):
    assert app.main(["--sim", spec, "--fast", "--out", str(tmp_path), "all", "--rounds", "20",
                     "--seconds", "2"]) == 0


def test_cli_old_command_names_and_errors(tmp_path):
    base = ["--sim", "2,1", "--fast", "--out", str(tmp_path)]
    assert app.main(base + ["delay", "--rounds", "10", "--dry-run"]) == 0
    assert app.main(base + ["layout", "--rounds", "10", "--dry-run"]) == 0
    assert app.main(base + ["status"]) == 0
    assert app.main(base + ["field", "--dim", "3"]) == 1
    assert app.main(["--sim", "2", "--out", str(tmp_path), "scan"]) == 2


@pytest.mark.parametrize("argv, ble, command", [
    (["--ble", "console"], "", "console"),          # bare --ble before a command
    (["--ble", "track", "--seconds", "30"], "", "track"),
    (["--ble", "myhub", "scan"], "myhub", "scan"),  # --ble NAME still works
    (["--port", "COM3", "scan"], None, "scan"),
])
def test_ble_flag_does_not_swallow_command(argv, ble, command):
    args = PARSER.parse_args(app.split_ble(argv))
    assert (args.ble, args.command) == (ble, command)
