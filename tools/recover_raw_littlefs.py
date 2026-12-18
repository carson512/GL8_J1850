#!/usr/bin/env python3
"""Carve J1850 logger records from a raw LittleFS partition image."""

import argparse
import csv
from pathlib import Path
import struct


def j1850_crc(data: bytes) -> int:
    reg = 0xFF
    for value in data:
        bit = 0x80
        for _ in range(8):
            if value & bit:
                poly = 0x01 if reg & 0x80 else 0x1C
                reg = (((reg << 1) | 1) & 0xFF) ^ poly
            else:
                poly = 0x1D if reg & 0x80 else 0
                reg = ((reg << 1) & 0xFF) ^ poly
            bit >>= 1
    return (~reg) & 0xFF


def record_at(image: bytes, offset: int):
    if offset + 10 > len(image) or image[offset] != 0xA5:
        return None
    timestamp = struct.unpack_from("<I", image, offset + 1)[0]
    length = image[offset + 5]
    if not 4 <= length <= 12 or offset + 6 + length > len(image):
        return None
    frame = image[offset + 6 : offset + 6 + length]
    if j1850_crc(frame[:-1]) != frame[-1]:
        return None
    return timestamp, frame, offset + 6 + length


def carve(image: bytes):
    runs = []
    offset = 0
    while offset < len(image):
        first = record_at(image, offset)
        if first is None:
            offset += 1
            continue
        run = []
        cursor = offset
        previous_timestamp = None
        while True:
            record = record_at(image, cursor)
            if record is None:
                break
            timestamp, frame, next_offset = record
            if previous_timestamp is not None and timestamp < previous_timestamp:
                break
            run.append((cursor, timestamp, frame))
            previous_timestamp = timestamp
            cursor = next_offset
        # Two consecutive CRC-valid records make accidental matches extremely
        # unlikely. Isolated records are intentionally excluded from recovery.
        if len(run) >= 2:
            runs.append(run)
            offset = cursor
        else:
            offset += 1
    return runs


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("image", type=Path)
    parser.add_argument("--output", type=Path, default=Path("recovered_logs"))
    args = parser.parse_args()
    image = args.image.read_bytes()
    args.output.mkdir(parents=True, exist_ok=True)

    runs = carve(image)
    # LittleFS copy-on-write may retain older duplicate copies. Keep the first
    # physical copy of an identical timestamp/frame pair and report duplicates.
    seen = set()
    rows = []
    duplicates = 0
    for run_id, run in enumerate(runs):
        for offset, timestamp, frame in run:
            key = (timestamp, frame)
            if key in seen:
                duplicates += 1
                continue
            seen.add(key)
            rows.append((run_id, offset, timestamp, frame))

    csv_path = args.output / "j1850_recovered.csv"
    txt_path = args.output / "j1850_recovered.txt"
    with csv_path.open("w", newline="", encoding="utf-8-sig") as handle:
        writer = csv.writer(handle)
        writer.writerow(["run", "image_offset", "timestamp_ms", "length", "frame_hex"])
        for run_id, offset, timestamp, frame in rows:
            writer.writerow([run_id, f"0x{offset:06X}", timestamp, len(frame), frame.hex(" ").upper()])
    with txt_path.open("w", encoding="utf-8") as handle:
        for run_id, offset, timestamp, frame in rows:
            handle.write(f"run={run_id:04d} offset=0x{offset:06X} t={timestamp:10d} RX: {frame.hex(' ').upper()}\n")

    print(f"image_bytes={len(image)}")
    print(f"valid_runs={len(runs)}")
    print(f"recovered_records={len(rows)}")
    print(f"duplicate_records={duplicates}")
    print(csv_path)
    print(txt_path)


if __name__ == "__main__":
    main()
