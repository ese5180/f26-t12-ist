import math
import random

from ist.protocol import M_PER_DTU, Board, Diag, Fail, Identity, Range, Simple, parse_line


def test_parse_range_with_prompt_and_ansi():
    m = parse_line("\x1b[1;32muart:~$ \x1b[m@R 17 1a2b 3c4d 2034 812 790 770 9500 118", 1.5)
    assert isinstance(m, Range)
    assert (m.seq, m.init, m.resp, m.mm) == (17, 0x1A2B, 0x3C4D, 2034)
    assert m.pair == (0x1A2B, 0x3C4D) and m.t == 1.5 and m.raw is None


def test_parse_raw_range_and_tof():
    tof = 2.5 / M_PER_DTU
    db, da = 98_304_000, 65_536_007
    ra, rb = round(2 * tof + db), round(2 * tof + da)
    m = parse_line(f"@R 3 0001 0002 2500 1 1 1 1 1 {ra} {rb} {da} {db}")
    assert abs(m.tof_m() - 2.5) < 0.005


def test_parse_other_lines():
    assert isinstance(parse_line("@F 9 1a2b 3c4d 2"), Fail)
    assert parse_line("@F 9 1a2b 3c4d 2").why == "no response at initiator"
    i = parse_line("@I 1a2b c386bbc4cd613e30 404c404c 16436 1500 0 hub 2")
    assert isinstance(i, Identity) and i.role == "hub" and i.otp == 0x404C404C
    n = parse_line("@N 3c4d 0011223344556677 404c404c 16436 20261109 anchor 1 4000 0 1000 1.2.0 2")
    assert isinstance(n, Board) and n.role == "anchor" and n.has_pos
    assert n.pos_mm == (4000, 0, 1000) and n.factory_delay == 0x404C
    k = parse_line("@K 4 1a2b 3 4")
    assert isinstance(k, Simple) and k.kind == "K" and k.fields == ["4", "1a2b", "3", "4"]
    assert parse_line("random boot text") is None


def test_factory_delay_blank_otp():
    b = parse_line("@N 3c4d 0011223344556677 00000000 16436 0 tag 0 0 0 0")
    assert b.factory_delay is None


def test_diag_powers():
    # Equal first-path and total power gives about 0 dB difference.
    pacc = 120
    rx = -80.0
    cir = int(10 ** ((rx + 121.74) / 10) * pacc * pacc / 131072)
    f = int(math.sqrt(10 ** ((rx + 121.74) / 10) * pacc * pacc / 3))
    fp_dbm, rx_dbm = Diag(f, f, f, cir, pacc).powers_dbm()
    assert abs(rx_dbm - rx) < 0.1 and abs(fp_dbm - rx) < 0.1


# ---- the firmware's integer DS-TWR formula (dwm1001_twr/src/uwb_radio.c) ----

MM_PER_DTU_E5 = 469036


def dstwr_mm_firmware(ra, rb, da, db):
    """Line-by-line port of uwb_dstwr_mm()."""
    if (ra | rb | da | db) & 0x80000000:
        return None
    num = ra * rb - da * db
    den = ra + rb + da + db
    if den == 0:
        return None
    neg = num < 0
    mag = -num if neg else num
    q, r = divmod(mag, den)
    assert q < 2 ** 31 and r * MM_PER_DTU_E5 < 2 ** 64
    mm_e5 = q * MM_PER_DTU_E5 + (r * MM_PER_DTU_E5) // den
    v = (mm_e5 + 50000) // 100000
    if v > 1_000_000:
        return None
    return -v if neg else v


def test_firmware_integer_range_matches_float():
    rng = random.Random(4)
    for _ in range(2000):
        dist = rng.uniform(-0.5, 40.0)
        tof = dist / M_PER_DTU
        drift_a = 1 + rng.uniform(-20e-6, 20e-6)   # crystal error of each board
        drift_b = 1 + rng.uniform(-20e-6, 20e-6)
        db_true = rng.uniform(1.5e-3, 10e-3) / 15.65e-12
        da_true = rng.uniform(1.0e-3, 10e-3) / 15.65e-12
        ra = round((2 * tof + db_true) * drift_a)
        da = round(da_true * drift_a)
        rb = round((2 * tof + da_true) * drift_b)
        db = round(db_true * drift_b)
        mm = dstwr_mm_firmware(ra, rb, da, db)
        exact = (ra * rb - da * db) / (ra + rb + da + db) * M_PER_DTU * 1000
        assert mm is not None and abs(mm - exact) <= 0.6
        # +-20 ppm clock drift adds well under a millimetre; the rest is the
        # integer timestamps (+-0.5 unit = 2.3 mm each).
        assert abs(mm - dist * 1000) < 3.0  # +-0.5 unit timestamp rounding


def test_firmware_constant():
    assert abs(MM_PER_DTU_E5 / 1e5 - M_PER_DTU * 1000) < 1e-4


def test_parse_mode_line():
    m = parse_line("@M track 2 2 1")
    assert isinstance(m, Simple) and m.kind == "M" and m.fields == ["track", "2", "2", "1"]
