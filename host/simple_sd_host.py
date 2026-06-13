from __future__ import annotations

import argparse
from pathlib import Path
from typing import Callable

import serial


class HostError(RuntimeError):
    pass


def _read_line(ser: serial.Serial) -> str:
    raw = ser.readline()
    if not raw:
        raise HostError("Timeout waiting for line response")
    return raw.decode("ascii", errors="replace").strip("\r\n")


def _parse_prefixed_int(line: str, prefix: str) -> int:
    if not line.startswith(prefix):
        raise HostError(f"Expected '{prefix}*', got '{line}'")
    try:
        return int(line[len(prefix) :].strip(), 10)
    except ValueError as exc:
        raise HostError(f"Invalid number in line '{line}'") from exc


def _raise_if_err(line: str) -> None:
    if line.startswith("-ERR "):
        raise HostError(line)


class SimpleSdHost:
    def __init__(self, port: str, baud: int = 921600, timeout: float = 30.0):
        self.ser = serial.Serial(port, baud, timeout=timeout)
        self.ser.reset_input_buffer()
        self.ser.reset_output_buffer()

    def close(self) -> None:
        self.ser.close()

    def __enter__(self) -> "SimpleSdHost":
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self.close()

    def _send_line(self, line: str) -> None:
        self.ser.write((line + "\n").encode("ascii"))

    def ping(self) -> str:
        self._send_line("PING")
        line = _read_line(self.ser)
        _raise_if_err(line)
        return line

    def mount(self) -> str:
        self._send_line("MOUNT")
        line = _read_line(self.ser)
        _raise_if_err(line)
        return line

    def delete_file(self, filename: str) -> str:
        
        filename = filename.strip()
        if not filename:
            raise HostError("Empty Filename")

        self._send_line(f"DEL {filename}")
        line = _read_line(self.ser)
        _raise_if_err(line)

        if line.startswith("+OK"):
            return line
        raise HostError("Empty Filename")

    def play_file(self, filename: str) -> str:

        filename = filename.strip()
        if not filename:
            raise HostError("Empty Filename")

        self._send_line(f"PLAY {filename}")
        line = _read_line(self.ser)
        _raise_if_err(line)

        if line.startswith("+OK"):
            return line
        raise HostError(f"Unexpected PLAY response '{line}'")

    def list_dir(self) -> list[tuple[str, int]]:
        self._send_line("LS")
        first = _read_line(self.ser)
        _raise_if_err(first)
        count = _parse_prefixed_int(first, "+LIST ")
        rows: list[tuple[str, int]] = []
        for _ in range(count):
            row = _read_line(self.ser)
            parts = row.rsplit(" ", 1)
            if len(parts) != 2:
                raise HostError(f"Malformed LS row '{row}'")
            rows.append((parts[0], int(parts[1], 10)))
        return rows

    def upload_file(
        self,
        local_path: str | Path,
        remote_name: str | None = None,
        progress: Callable[[int, int], None] | None = None,
    ) -> int:
        path = Path(local_path)
        size = path.stat().st_size
        name = remote_name or path.name

        self._send_line(f"PUT {name} {size}")
        ready = _read_line(self.ser)
        _raise_if_err(ready)
        chunk_size = _parse_prefixed_int(ready, "+READY ")
        if chunk_size <= 0:
            raise HostError(f"Bad chunk size '{ready}'")

        sent = 0
        with path.open("rb") as f:
            while sent < size:
                chunk = f.read(min(chunk_size, size - sent))
                if not chunk:
                    break
                self.ser.write(chunk)
                ack = _read_line(self.ser)
                _raise_if_err(ack)
                ack_count = _parse_prefixed_int(ack, "+ACK ")
                if ack_count != len(chunk):
                    raise HostError(f"ACK mismatch expected {len(chunk)} got {ack_count}")
                sent += ack_count
                if progress:
                    progress(sent, size)

        done = _read_line(self.ser)
        _raise_if_err(done)
        if done != "+OK PUT":
            raise HostError(f"Unexpected PUT completion '{done}'")
        return sent


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Minimal UART SD host helper")
    parser.add_argument("-p", "--port", required=True, help="Serial port (e.g. COM3)")
    parser.add_argument("-b", "--baud", type=int, default=921600, help="Baud rate (default: 921600)")
    parser.add_argument("-t", "--timeout", type=float, default=30.0, help="Timeout seconds (default: 30)")

    sub = parser.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    sub.add_parser("mount")
    sub.add_parser("ls")
    put = sub.add_parser("put")
    put.add_argument("local_path")
    put.add_argument("remote_name", nargs="?")
    return parser


def _progress(done: int, total: int) -> None:
    pct = 100 if total == 0 else int((done * 100) / total)
    print(f"\rupload {done}/{total} ({pct}%)", end="", flush=True)


def main() -> int:
    args = _build_parser().parse_args()
    try:
        with SimpleSdHost(port=args.port, baud=args.baud, timeout=args.timeout) as host:
            if args.cmd == "ping":
                print(host.ping())
            elif args.cmd == "mount":
                print(host.mount())
            elif args.cmd == "ls":
                rows = host.list_dir()
                for name, size in rows:
                    print(f"{name}\t{size}")
            elif args.cmd == "put":
                sent = host.upload_file(args.local_path, args.remote_name, progress=_progress)
                print()
                print(f"sent {sent} bytes")
    except HostError as exc:
        print(f"error: {exc}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
