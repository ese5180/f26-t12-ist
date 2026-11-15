"""The Bluetooth link against a stand-in for bleak (no adapter needed), and
the simulator link's command handling."""
import sys
import time
import types

import pytest

from ist import link as linkmod
from ist.link import BleLink, LinkError, SimLink
from ist.sim import SimHub, default_layout


class FakeDevice:
    def __init__(self, name, address):
        self.name, self.address = name, address


class FakeAdv:
    def __init__(self, local_name):
        self.local_name = local_name


class FakeClient:
    """Enough of bleak.BleakClient for BleLink."""
    last = None
    mtu = 247

    def __init__(self, dev, disconnected_callback=None):
        self.dev, self.cb = dev, disconnected_callback
        self.is_connected = False
        self.mtu_size = FakeClient.mtu
        self.writes = []
        self.notify = None
        FakeClient.last = self

    async def connect(self):
        self.is_connected = True

    async def start_notify(self, uuid, handler):
        assert uuid == linkmod.NUS_TX
        self.notify = handler

    async def write_gatt_char(self, uuid, data, response=False):
        assert uuid == linkmod.NUS_RX and response is False
        if not self.is_connected:
            raise OSError("not connected")
        self.writes.append(bytes(data))

    async def disconnect(self):
        self.is_connected = False

    def drop(self):
        self.is_connected = False
        self.cb(self)


@pytest.fixture
def fake_bleak(monkeypatch):
    devices = [(FakeDevice(None, "AA:BB:CC:00:00:01"), FakeAdv("ist-tag")),
               (FakeDevice("ist-hub", "AA:BB:CC:00:00:02"), FakeAdv("ist-hub"))]

    class FakeScanner:
        @staticmethod
        async def find_device_by_filter(match, timeout=10.0):
            for dev, adv in devices:
                if match(dev, adv):
                    return dev
            return None

    mod = types.ModuleType("bleak")
    mod.BleakClient = FakeClient
    mod.BleakScanner = FakeScanner
    monkeypatch.setitem(sys.modules, "bleak", mod)
    FakeClient.mtu = 247
    return devices


def wait_line(lk, timeout=2.0):
    end = time.time() + timeout
    while time.time() < end:
        line = lk.read_line(0.05)
        if line is not None:
            return line
    return None


def test_ble_connects_by_name_and_reassembles_lines(fake_bleak):
    lk = BleLink("ist-hub", timeout=1)
    try:
        assert lk.address == "AA:BB:CC:00:00:02" and lk.mtu == 247 and lk.alive
        lk.send("mode track 0")
        client = FakeClient.last
        assert client.writes == [b"mode track 0\n"]
        # One line split over notifications, and several lines in one.
        client.notify(0, bytearray(b"@M track 1 "))
        client.notify(0, bytearray(b"1 1\n@A 100 2\n@R 1 1a2b 3c4d 2034 8"))
        client.notify(0, bytearray(b"12 790 770 9500 118\n"))
        assert wait_line(lk) == "@M track 1 1 1"
        assert wait_line(lk) == "@A 100 2"
        assert wait_line(lk) == "@R 1 1a2b 3c4d 2034 812 790 770 9500 118"
    finally:
        lk.close()
    assert not FakeClient.last.is_connected and not lk.alive


def test_ble_connects_by_address_or_advertised_name(fake_bleak):
    lk = BleLink("aa:bb:cc:00:00:01", timeout=1)
    assert lk.address == "AA:BB:CC:00:00:01"
    lk.close()
    lk = BleLink("IST-TAG", timeout=1)      # name only in the advertisement
    assert lk.address == "AA:BB:CC:00:00:01"
    lk.close()


def test_ble_not_found_and_lost_link(fake_bleak):
    with pytest.raises(LinkError, match="not found"):
        BleLink("ist-nobody", timeout=1)
    lk = BleLink("ist-hub", timeout=1)
    FakeClient.last.drop()
    assert not lk.alive
    with pytest.raises(LinkError, match="lost"):
        lk.send("id")
    lk.close()


def test_ble_refuses_a_command_longer_than_one_write(fake_bleak):
    FakeClient.mtu = 40
    lk = BleLink("ist-hub", timeout=1)
    try:
        lk.send("setcal 1a2b 16460 20261114")            # 27 bytes: fits 37
        with pytest.raises(LinkError, match="too long"):
            lk.send("track 0 1a2b,1a2c,1a2d 3c4d,3c4e,3c4f,3c50")
    finally:
        lk.close()


def test_ble_without_bleak_says_how_to_install(monkeypatch):
    monkeypatch.setitem(sys.modules, "bleak", None)
    with pytest.raises(LinkError, match="pip install bleak"):
        BleLink("ist-hub", timeout=1)


def test_sim_link_is_free_as_soon_as_a_command_ends():
    hub = SimHub(default_layout(anchors=1, tags=1))
    lk = SimLink(hub)
    lk.send("scan 1")
    got = []
    while True:
        line = lk.read_line(0)
        if line is None:
            break
        got.append(line)
    assert got[-1] == "@D scan 3"
    lk.send("id")                           # not "busy": the scan is over
    assert lk.read_line(0).startswith("@I ")
