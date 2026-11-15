"""Links to the hub: Bluetooth (bleak), USB serial (pyserial), or the
simulator. Each link sends command lines and yields received lines.
"""
from __future__ import annotations

import queue
import threading
import time
from typing import Callable, Iterable, List, Optional

NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # PC -> hub (write)
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # hub -> PC (notify)


class LinkError(Exception):
    """The link could not be opened, or went away."""


class Link:
    """Base: a line queue filled by a reader."""

    name = "link"

    def __init__(self) -> None:
        self._q: "queue.Queue[str]" = queue.Queue()
        self.log: Optional[object] = None  # file-like, gets every line with a timestamp
        self.echo: Optional[Callable[[str], None]] = None  # called with every `@` line
        self.alive = True                  # False once the link is lost

    def _got(self, line: str) -> None:
        line = line.rstrip("\r\n")
        if self.log is not None:
            self.log.write(f"{time.time():.3f} < {line}\n")
        if self.echo is not None and "@" in line:
            self.echo(line[line.index("@"):])
        self._q.put(line)

    def send(self, cmd: str) -> None:
        if not self.alive:
            raise LinkError(f"the {self.name} link to the hub is lost")
        if self.log is not None:
            self.log.write(f"{time.time():.3f} > {cmd}\n")
        if self.echo is not None:
            self.echo(f"> {cmd}")
        self._send(cmd)

    def _send(self, cmd: str) -> None:
        raise NotImplementedError

    def read_line(self, timeout: float) -> Optional[str]:
        try:
            return self._q.get(timeout=max(timeout, 0.0))
        except queue.Empty:
            return None

    def drain(self) -> None:
        while not self._q.empty():
            self._q.get_nowait()

    def close(self) -> None:
        pass


class SerialLink(Link):
    """The hub's USB serial port (J-Link virtual COM port, 115200 8N1)."""

    name = "USB"

    def __init__(self, port: str, baud: int = 115200) -> None:
        super().__init__()
        try:
            import serial  # pyserial
        except ImportError as e:  # pragma: no cover - depends on the PC
            raise LinkError("pyserial is missing: pip install pyserial "
                            "(or run through tools\\ncs.cmd python ...)") from e
        self._ser = serial.Serial(port, baud, timeout=0.1)
        self._stop = False
        self._t = threading.Thread(target=self._reader, daemon=True)
        self._t.start()
        self._ser.write(b"\r")

    def _reader(self) -> None:
        buf = b""
        while not self._stop:
            try:
                chunk = self._ser.read(256)
            except Exception:  # port closed or unplugged
                self.alive = self._stop
                break
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                self._got(line.decode("ascii", "replace"))

    def _send(self, cmd: str) -> None:
        self._ser.write(f"uwb {cmd}\r".encode("ascii"))

    def close(self) -> None:
        self._stop = True
        try:
            self._ser.close()
        except Exception:
            pass


class BleLink(Link):
    """The hub's Nordic UART service, through bleak.

    `target` is the advertised name (default ist-hub) or a Bluetooth address.
    bleak runs on its own thread with its own event loop; the rest of the
    program stays synchronous. The hub serves one central at a time, and the
    connection is unauthenticated, so no pairing is needed.
    """

    name = "Bluetooth"

    def __init__(self, target: str = "ist-hub", timeout: float = 15.0) -> None:
        super().__init__()
        try:
            import bleak  # noqa: F401
        except ImportError as e:
            raise LinkError("bleak is missing: pip install bleak") from e
        import asyncio
        self.target = target
        self.address = ""
        self.mtu = 23
        self._loop = asyncio.new_event_loop()
        self._ready = threading.Event()
        self._closing: Optional[object] = None   # asyncio.Event, made on the loop
        self._err: Optional[BaseException] = None
        self._client = None
        self._buf = ""
        self._t = threading.Thread(target=self._run, args=(timeout,), daemon=True)
        self._t.start()
        if not self._ready.wait(timeout + 20) or self._err is not None:
            self.alive = False
            why = self._err if self._err is not None else "timed out"
            raise LinkError(f"could not connect to '{target}' over Bluetooth: {why}")

    def _run(self, timeout: float) -> None:
        import asyncio
        from bleak import BleakClient, BleakScanner

        want = self.target.lower()

        def match(dev, adv) -> bool:
            names = {(dev.name or "").lower(), (getattr(adv, "local_name", None) or "").lower()}
            return want in names or (dev.address or "").lower() == want

        async def main() -> None:
            self._closing = asyncio.Event()
            try:
                dev = await BleakScanner.find_device_by_filter(match, timeout=timeout)
                if dev is None:
                    raise RuntimeError(
                        "not found. Is the hub powered and in range, and is no phone or "
                        "other program connected to it? (It stops advertising while connected.)")
                self._client = BleakClient(dev, disconnected_callback=self._lost)
                await self._client.connect()
                await self._client.start_notify(NUS_TX, self._notify)
                self.address = dev.address
                # BlueZ only knows the negotiated MTU after asking for it.
                acquire = getattr(getattr(self._client, "_backend", None), "_acquire_mtu", None)
                if acquire is not None:
                    try:
                        await acquire()
                    except Exception:  # keep the default
                        pass
                self.mtu = int(getattr(self._client, "mtu_size", 23) or 23)
            except BaseException as e:  # noqa: BLE001 - reported to the caller
                self._err = e
                self._ready.set()
                return
            self._ready.set()
            await self._closing.wait()
            try:
                await self._client.disconnect()
            except Exception:  # already gone
                pass

        asyncio.set_event_loop(self._loop)
        self._loop.run_until_complete(main())

    def _lost(self, _client) -> None:
        self.alive = False

    def _notify(self, _handle, data: bytearray) -> None:
        # Lines end with '\n'; a notification may hold several lines or a
        # part of one.
        self._buf += bytes(data).decode("ascii", "replace")
        while "\n" in self._buf:
            line, self._buf = self._buf.split("\n", 1)
            self._got(line)

    def _send(self, cmd: str) -> None:
        import asyncio
        data = (cmd + "\n").encode("ascii")
        # One command must fit one write: the hub takes a write without a
        # line end as a complete line. (An MTU of 23 may just mean "not
        # reported"; then the write itself decides.)
        if self.mtu > 23 and len(data) > self.mtu - 3:
            raise LinkError(f"command too long for this Bluetooth connection "
                            f"({len(data)} bytes, limit {self.mtu - 3}): '{cmd}'")
        fut = asyncio.run_coroutine_threadsafe(
            self._client.write_gatt_char(NUS_RX, data, response=False), self._loop)
        try:
            fut.result(5)
        except Exception as e:
            self.alive = False
            raise LinkError(f"Bluetooth write failed: {e!r}") from e

    def close(self) -> None:
        if self._closing is not None and self._loop.is_running():
            self._loop.call_soon_threadsafe(self._closing.set)
            self._t.join(5)
        self.alive = False


class SimLink(Link):
    """In-process simulated hub (ist.sim.SimHub)."""

    name = "simulator"

    def __init__(self, hub) -> None:
        super().__init__()
        self.hub = hub
        self._gen: Optional[Iterable[str]] = None
        self._peek: Optional[str] = None    # the running command's next line

    def _advance(self) -> None:
        """Fetch the running command's next line; the command is over (and
        the hub free for the next one) as soon as there is none.
        """
        try:
            self._peek = next(self._gen)
        except StopIteration:
            self._gen = self._peek = None

    def _send(self, cmd: str) -> None:
        f = cmd.split()
        word = f[0] if f else ""
        if self._gen is not None:
            # A command is running: the hub takes only these in the meantime.
            if word in ("setpos", "id") or (word == "mode" and len(f) == 1):
                for line in self.hub.handle(cmd):
                    self._got(line)
                return
            if word not in ("stop", "mode"):
                self._got("@E busy")
                return
            # stop, or a new mode: the running command winds down and prints
            # its closing lines.
            self.hub.stop = True
            while self._gen is not None:
                self._got(self._peek)
                self._advance()
            self.hub.stop = False
            if word == "stop" or f[1:2] == ["idle"]:
                return
        if word == "stop":
            return
        self._gen = iter(self.hub.handle(cmd))
        self._advance()

    def read_line(self, timeout: float) -> Optional[str]:
        if self._gen is not None:
            line = self._peek
            self._advance()
            self._got(line)
        return super().read_line(0.0)


def find_hub_port() -> Optional[str]:
    """The serial port whose board answers `uwb id` as a hub."""
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    ports: List[str] = []
    for p in list_ports.comports():
        desc = f"{p.description} {p.manufacturer or ''}"
        if "JLink" in desc or "J-Link" in desc or "SEGGER" in desc:
            ports.insert(0, p.device)
        else:
            ports.append(p.device)
    for dev in ports:
        try:
            link = SerialLink(dev)
        except Exception:
            continue
        try:
            link.send("id")
            end = time.time() + 1.5
            while time.time() < end:
                line = link.read_line(end - time.time())
                if line and "@I " in line and line.split()[-2:-1] == ["hub"]:
                    return dev
        finally:
            link.close()
    return None
