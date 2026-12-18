#!/usr/bin/env python3
"""Download every LittleFS J1850 segment through the ESP32 USB serial port."""

import argparse
from pathlib import Path
import re
import time

import serial


BEGIN = b"J1850_DUMP_V1_BEGIN"
END = b"J1850_DUMP_V1_END"
FILE_RE = re.compile(rb"FILE ([0-7]) ([0-9]+)\r?\n$")


def read_until_line(port: serial.Serial, wanted: bytes, deadline: float) -> None:
    while time.monotonic() < deadline:
        if port.readline().strip() == wanted:
            return
    raise TimeoutError(f"Timed out waiting for {wanted.decode()}")


def read_exact(port: serial.Serial, size: int, deadline: float) -> bytes:
    payload = bytearray()
    while len(payload) < size and time.monotonic() < deadline:
        payload.extend(port.read(min(4096, size - len(payload))))
    if len(payload) != size:
        raise IOError(f"expected {size} bytes, received {len(payload)}")
    return bytes(payload)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="COM4")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--output", type=Path, default=Path("downloaded_logs"))
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)

    # Configure modem-control lines before opening the Windows handle. Setting
    # them only after Serial(...) opens can pulse ESP32 EN/GPIO0 and consume a
    # log segment on every download attempt.
    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.timeout = 1
    port.write_timeout = 2
    port.dtr = False
    port.rts = False
    port.open()
    try:
        time.sleep(0.25)
        port.reset_input_buffer()
        port.write(b"DUMPLOGS\n")
        port.flush()
        read_until_line(port, BEGIN, time.monotonic() + 10)

        downloaded = 0
        next_header_deadline = time.monotonic() + 20
        while True:
            line = port.readline()
            if not line:
                if time.monotonic() >= next_header_deadline:
                    raise TimeoutError("Serial transfer stopped before completion")
                continue
            if line.strip() == END:
                break
            match = FILE_RE.fullmatch(line)
            if not match:
                continue

            segment = int(match.group(1))
            size = int(match.group(2))
            try:
                payload = read_exact(port, size, time.monotonic() + 60)
            except IOError as error:
                raise IOError(f"Segment {segment}: {error}") from error
            marker = port.readline()  # newline preceding END_FILE
            if marker not in (b"\n", b"\r\n"):
                raise IOError(f"Segment {segment}: malformed end separator")
            if port.readline().strip() != f"END_FILE {segment}".encode():
                raise IOError(f"Segment {segment}: missing end marker")

            target = args.output / f"j1850_{segment:02d}.bin"
            target.write_bytes(payload)
            downloaded += 1
            print(f"Saved {target} ({size} bytes)")
            next_header_deadline = time.monotonic() + 20

    finally:
        port.close()

    print(f"Completed: {downloaded} segment(s)")


if __name__ == "__main__":
    main()
