#!/usr/bin/env python3
"""Safely download all ESP32 J1850 LittleFS logs, then clear the device.

Data is first written to a temporary directory and verified against the serial
protocol's announced sizes. A SHA-256 manifest is committed into a timestamped
directory before the destructive CLEARLOGS command is sent.
"""

import argparse
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import time

import serial


BEGIN = b"J1850_DUMP_V1_BEGIN"
END = b"J1850_DUMP_V1_END"
CLEAR_OK = b"J1850_CLEAR_OK"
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


def durable_write(path: Path, payload: bytes) -> None:
    with path.open("wb") as handle:
        handle.write(payload)
        handle.flush()
        os.fsync(handle.fileno())


def unique_timestamp_dir(root: Path) -> Path:
    stamp = datetime.now().strftime("%Y-%m-%d_%H-%M-%S")
    candidate = root / stamp
    suffix = 1
    while candidate.exists() or candidate.with_name(f".{candidate.name}.partial").exists():
        candidate = root / f"{stamp}_{suffix:02d}"
        suffix += 1
    return candidate


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Extract verified LittleFS logs and then clear the ESP32"
    )
    parser.add_argument("--port", default="COM3")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument(
        "--output-root", type=Path, default=Path("extracted_logs"),
        help="parent directory for YYYY-MM-DD_HH-MM-SS capture directories",
    )
    args = parser.parse_args()

    args.output_root.mkdir(parents=True, exist_ok=True)
    final_dir = unique_timestamp_dir(args.output_root)
    partial_dir = final_dir.with_name(f".{final_dir.name}.partial")
    partial_dir.mkdir()

    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.timeout = 1
    port.write_timeout = 2
    port.dtr = False
    port.rts = False

    manifest = {
        "extracted_at": datetime.now().astimezone().isoformat(timespec="seconds"),
        "port": args.port,
        "baud": args.baud,
        "segments": [],
    }
    committed = False
    try:
        port.open()
        time.sleep(0.25)
        port.reset_input_buffer()
        port.write(b"DUMPLOGS\n")
        port.flush()
        read_until_line(port, BEGIN, time.monotonic() + 10)

        seen = set()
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
            if segment in seen:
                raise IOError(f"duplicate segment {segment}")
            payload = read_exact(port, size, time.monotonic() + 60)
            if port.readline() not in (b"\n", b"\r\n"):
                raise IOError(f"Segment {segment}: malformed end separator")
            if port.readline().strip() != f"END_FILE {segment}".encode():
                raise IOError(f"Segment {segment}: missing end marker")
            if size < 16 or payload[:4] != b"WPVJ":
                raise IOError(f"Segment {segment}: invalid J1850 file header")

            name = f"j1850_{segment:02d}.bin"
            durable_write(partial_dir / name, payload)
            digest = hashlib.sha256(payload).hexdigest()
            manifest["segments"].append(
                {"segment": segment, "file": name, "size": size, "sha256": digest}
            )
            seen.add(segment)
            print(f"Saved and verified {name} ({size} bytes, sha256={digest})")
            next_header_deadline = time.monotonic() + 20

        if not seen:
            raise RuntimeError("Device returned no log segments; refusing to clear")

        manifest_path = partial_dir / "manifest.json"
        manifest_path.write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
        partial_dir.rename(final_dir)
        committed = True
        print(f"Capture committed to {final_dir.resolve()}")

        port.reset_input_buffer()
        port.write(b"CLEARLOGS CONFIRM\n")
        port.flush()
        read_until_line(port, CLEAR_OK, time.monotonic() + 10)
        print("ESP32 LittleFS J1850 logs cleared successfully")
    finally:
        if port.is_open:
            port.close()
        if not committed and partial_dir.exists():
            print(f"Extraction failed; device was NOT cleared. Partial data: {partial_dir}")


if __name__ == "__main__":
    main()
