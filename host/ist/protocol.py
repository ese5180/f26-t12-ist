"""Hub line protocol: parsing of the `@` lines and radio constants.

The hub (dwm1001_twr, role hub) answers every command with lines that start
with `@` and a letter. Anything else on the link (shell prompt, echo, boot
messages) is ignored. See dwm1001_twr/src/hub.c for the authoritative list.
"""
from __future__ import annotations

import math
import re
from dataclasses import dataclass, field
from typing import Optional, Tuple, Union

# Speed of light in air and the DW1000 time unit (1 / (128 * 499.2 MHz)).
C_AIR = 299_702_547.0
DTU_S = 1.0 / (128 * 499.2e6)
M_PER_DTU = C_AIR * DTU_S  # 4.690 mm of range per DW1000 time unit

ANT_DELAY_NOMINAL = 16436
ANT_DELAY_MIN = 15000
ANT_DELAY_MAX = 18000

# DW1000 receive-power constant for 64 MHz PRF (User Manual 4.7).
_A_PRF64 = 121.74

FAIL_REASONS = {
    1: "no poll",
    2: "no response at initiator",
    3: "no final",
    4: "no report",
    5: "inconsistent timestamps",
}

ROLES = ("hub", "anchor", "tag")


@dataclass
class Identity:
    addr: int
    hwid: str
    otp: int
    delay: int
    reply_uus: int
    cal_id: int
    role: str
    proto: int


@dataclass
class Board:
    addr: int
    hwid: str
    otp: int
    delay: int
    cal_id: int
    role: str
    has_pos: bool
    pos_mm: Tuple[int, int, int]
    version: str = ""
    proto: int = 0
    name: str = ""

    @property
    def factory_delay(self) -> Optional[int]:
        """Factory antenna delay from the OTP word, or None if blank."""
        for half in ((self.otp >> 16) & 0xFFFF, self.otp & 0xFFFF):
            if ANT_DELAY_MIN <= half <= ANT_DELAY_MAX:
                return half
        return None

    def to_json(self) -> dict:
        return {
            "addr": f"{self.addr:04x}", "hwid": self.hwid, "otp": f"{self.otp:08x}",
            "delay": self.delay, "cal_id": self.cal_id, "role": self.role,
            "has_pos": self.has_pos, "pos_mm": list(self.pos_mm),
            "version": self.version, "proto": self.proto, "name": self.name,
        }

    @classmethod
    def from_json(cls, d: dict) -> "Board":
        return cls(int(d["addr"], 16), d["hwid"], int(d["otp"], 16), int(d["delay"]),
                   int(d["cal_id"]), d["role"], bool(d["has_pos"]),
                   tuple(int(v) for v in d["pos_mm"]), d.get("version", ""),
                   int(d.get("proto", 0)), d.get("name", ""))


@dataclass
class Diag:
    fp1: int
    fp2: int
    fp3: int
    cir: int
    pacc: int

    def powers_dbm(self) -> Tuple[float, float]:
        """(first-path power, total receive power) in dBm."""
        n2 = float(max(self.pacc, 1)) ** 2
        fp = self.fp1 ** 2 + self.fp2 ** 2 + self.fp3 ** 2
        fp_dbm = 10 * math.log10(max(fp, 1) / n2) - _A_PRF64
        rx_dbm = 10 * math.log10(max(self.cir, 1) * 131072.0 / n2) - _A_PRF64
        return fp_dbm, rx_dbm

    def nlos_db(self) -> float:
        """Receive minus first-path power: < 6 dB clear path, > 10 dB likely blocked."""
        fp, rx = self.powers_dbm()
        return rx - fp


@dataclass
class Range:
    seq: int
    init: int
    resp: int
    mm: int
    diag: Diag
    raw: Optional[Tuple[int, int, int, int]] = None
    t: float = 0.0

    @property
    def m(self) -> float:
        return self.mm / 1000.0

    def tof_m(self) -> Optional[float]:
        """Range from the raw intervals (raw mode), in float."""
        if self.raw is None:
            return None
        ra, rb, da, db = self.raw
        return (ra * rb - da * db) / (ra + rb + da + db) * M_PER_DTU

    @property
    def pair(self) -> Tuple[int, int]:
        return (min(self.init, self.resp), max(self.init, self.resp))


@dataclass
class Fail:
    seq: int
    init: int
    resp: int
    reason: int
    t: float = 0.0

    @property
    def why(self) -> str:
        return FAIL_REASONS.get(self.reason, f"reason {self.reason}")


@dataclass
class Simple:
    """Any other @ line: kind letter plus its fields."""
    kind: str
    fields: list = field(default_factory=list)
    t: float = 0.0


Message = Union[Identity, Board, Range, Fail, Simple]

_LINE = re.compile(r"@([A-Z])((?:\s+\S+)*)")
_ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")


def _hex(s: str) -> int:
    return int(s, 16)


def parse_line(line: str, t: float = 0.0) -> Optional[Message]:
    """Parse one line from the hub; None if it carries no @ message."""
    line = _ANSI.sub("", line)
    i = line.find("@")
    if i < 0:
        return None
    m = _LINE.match(line[i:].strip())
    if not m:
        return None
    kind, f = m.group(1), m.group(2).split()
    try:
        if kind == "I" and len(f) >= 8:
            return Identity(_hex(f[0]), f[1], _hex(f[2]), int(f[3]), int(f[4]), int(f[5]),
                            f[6], int(f[7]))
        if kind == "N" and len(f) >= 10:
            return Board(_hex(f[0]), f[1], _hex(f[2]), int(f[3]), int(f[4]), f[5],
                         f[6] == "1", (int(f[7]), int(f[8]), int(f[9])),
                         f[10] if len(f) > 10 else "", int(f[11]) if len(f) > 11 else 0)
        if kind == "R" and len(f) >= 9:
            raw = tuple(int(v) for v in f[9:13]) if len(f) >= 13 else None
            return Range(int(f[0]), _hex(f[1]), _hex(f[2]), int(f[3]),
                         Diag(*(int(v) for v in f[4:9])), raw, t)
        if kind == "F" and len(f) >= 4:
            return Fail(int(f[0]), _hex(f[1]), _hex(f[2]), int(f[3]), t)
    except ValueError:
        return None
    return Simple(kind, f, t)


def welford():
    """Running mean/variance accumulator: returns (add, stats)."""
    state = [0, 0.0, 0.0]

    def add(x: float) -> None:
        state[0] += 1
        d = x - state[1]
        state[1] += d / state[0]
        state[2] += d * (x - state[1])

    def stats() -> Tuple[int, float, float]:
        n, mean, m2 = state
        return n, mean, (m2 / (n - 1)) ** 0.5 if n > 1 else float("nan")

    return add, stats
