"""Links to the hub: USB serial (pyserial), Bluetooth (bleak, optional), or
the simulator. Each link sends command lines and yields received lines.
"""
from __future__ import annotations

import queue
import threading
import time
from typing import Iterable, List, Optional

NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # PC -> hub (write)
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # hub -> PC (notify)


class Link:
    """Base: a line queue filled by a reader."""

    def __init__(self) -> None:
        self._q: "queue.Queue[str]" = queue.Queue()
        self.log: Optional[object] = None  # file-like, gets every line with a timestamp

    def _got(self, line: str) -> None:
        line = line.rstrip("\r\n")
        if self.log is not None:
            self.log.write(f"{time.time():.3f} < {line}\n")
        self._q.put(line)

    def send(self, cmd: str) -> None:
        if self.log is not None:
            self.log.write(f"{time.time():.3f} > {cmd}\n")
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

    def __init__(self, port: str, baud: int = 115200) -> None:
        super().__init__()
        try:
            import serial  # pyserial
        except ImportError as e:  # pragma: no cover - depends on the PC
            raise SystemExit("pyserial is missing: pip install pyserial "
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


class BleLink(Link):  # pragma: no cover - needs a Bluetooth adapter
    """The hub's Nordic UART service, through bleak."""

    def __init__(self, name: str = "ist-hub", timeout: float = 10.0) -> None:
        super().__init__()
        try:
            import asyncio
            import bleak  # noqa: F401
        except ImportError as e:
            raise SystemExit("bleak is missing: pip install bleak") from e
        import asyncio
        self._loop = asyncio.new_event_loop()
        self._ready = threading.Event()
        self._err: Optional[BaseException] = None
        self._client = None
        self._buf = ""
        self._t = threading.Thread(target=self._run, args=(name, timeout), daemon=True)
        self._t.start()
        if not self._ready.wait(timeout + 5) or self._err:
            raise SystemExit(f"could not connect to {name} over Bluetooth: {self._err}")

    def _run(self, name: str, timeout: float) -> None:
        import asyncio
        from bleak import BleakClient, BleakScanner

        async def main() -> None:
            try:
                dev = await BleakScanner.find_device_by_name(name, timeout=timeout)
                if dev is None:
                    raise RuntimeError("not found (is another PC or phone connected?)")
                self._client = BleakClient(dev)
                await self._client.connect()
                await self._client.start_notify(NUS_TX, self._notify)
            except BaseException as e:
                self._err = e
                self._ready.set()
                return
            self._ready.set()
            while self._client.is_connected:
                await asyncio.sleep(0.2)

        asyncio.set_event_loop(self._loop)
        self._loop.run_until_complete(main())

    def _notify(self, _handle, data: bytearray) -> None:
        self._buf += data.decode("ascii", "replace")
        while "\n" in self._buf:
            line, self._buf = self._buf.split("\n", 1)
            self._got(line)

    def _send(self, cmd: str) -> None:
        import asyncio
        fut = asyncio.run_coroutine_threadsafe(
            self._client.write_gatt_char(NUS_RX, (cmd + "\n").encode("ascii"), response=False),
            self._loop)
        fut.result(5)

    def close(self) -> None:
        import asyncio
        if self._client is not None:
            asyncio.run_coroutine_threadsafe(self._client.disconnect(), self._loop).result(5)


class SimLink(Link):
    """In-process simulated hub (ist.sim.SimHub)."""

    def __init__(self, hub) -> None:
        super().__init__()
        self.hub = hub
        self._gen: Optional[Iterable[str]] = None

    def _send(self, cmd: str) -> None:
        word = cmd.split()[0] if cmd.split() else ""
        if word == "stop":
            self._gen = None
            return
        if self._gen is not None and word in ("setpos", "id"):
            # Side command while another one runs, as the hub allows.
            for line in self.hub.handle(cmd):
                self._got(line)
            return
        self._gen = iter(self.hub.handle(cmd))

    def read_line(self, timeout: float) -> Optional[str]:
        if self._gen is not None:
            try:
                line = next(self._gen)
            except StopIteration:
                self._gen = None
            else:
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
