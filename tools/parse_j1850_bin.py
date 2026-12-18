#!/usr/bin/env python3
"""Convert a downloaded J1850 logger V1/V2 segment to CSV."""

import argparse
import csv
from pathlib import Path
import struct


TYPES = {
    0xA5: "RX_FRAME",
    0xA6: "TX_ATTEMPT",
    0xA7: "TX_RESULT",
    0xA8: "BUS_ERROR",
    0xA9: "STATE",
    0xAA: "POLL_EVENT",
}
ERRORS = {
    0x81: "BUS_BUSY", 0x82: "BUS_ERROR", 0x84: "RX_NOT_CONFIGURED",
    0x85: "PULSE_TOO_SHORT", 0x86: "PULSE_OUTSIDE_FRAME",
    0x87: "ARBITRATION_LOST", 0x88: "PULSE_TOO_LONG",
    0x89: "IFR_NOT_SUPPORTED", 0x90: "CRC_ERROR",
    0x91: "TX_ECHO_FAILED", 0x92: "TX_DATA_ECHO_FAILED",
}
POLL_EVENTS = {1: "REQUEST", 2: "RESPONSE", 3: "TIMEOUT"}
STATE_IDS = {0: "BOOT", 1: "POLLING", 2: "RAW_WEBSOCKET", 3: "RECORDING", 4: "TX_SOF_ECHO_MASK"}


def describe(kind, payload):
    if kind in (0xA5, 0xA6):
        return payload.hex(" ").upper()
    if kind == 0xA7 and payload:
        result = payload[0]
        return f"result=0x{result:02X}({ERRORS.get(result, 'OK' if result == 0 else 'UNKNOWN')}) frame={payload[1:].hex(' ').upper()}"
    if kind == 0xA8 and len(payload) == 6:
        count = struct.unpack_from("<I", payload, 2)[0]
        return f"operation={'TX' if payload[0] else 'RX'} error=0x{payload[1]:02X}({ERRORS.get(payload[1], 'UNKNOWN')}) count={count}"
    if kind == 0xA9 and len(payload) == 2:
        return f"state={STATE_IDS.get(payload[0], payload[0])} value={payload[1]}"
    if kind == 0xAA and len(payload) == 4:
        value = struct.unpack_from("<H", payload, 2)[0]
        return f"event={POLL_EVENTS.get(payload[0], payload[0])} pid=0x{payload[1]:02X} value={value}"
    return payload.hex(" ").upper()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("segment", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    data = args.segment.read_bytes()
    if len(data) < 16 or data[:4] != b"WPVJ":
        raise ValueError("Not a JVPW segment")
    _, version, segment, _, generation, boot_ms = struct.unpack_from("<IBBHII", data, 0)
    output = args.output or args.segment.with_suffix(".csv")
    records = []
    offset = 16
    while offset + 6 <= len(data):
        kind = data[offset]
        if kind not in TYPES:
            raise ValueError(f"Unknown record 0x{kind:02X} at 0x{offset:X}")
        timestamp = struct.unpack_from("<I", data, offset + 1)[0]
        size = data[offset + 5]
        end = offset + 6 + size
        if end > len(data):
            raise ValueError(f"Truncated record at 0x{offset:X}")
        payload = data[offset + 6:end]
        records.append((offset, timestamp, TYPES[kind], describe(kind, payload)))
        offset = end
    with output.open("w", newline="", encoding="utf-8-sig") as handle:
        writer = csv.writer(handle)
        writer.writerow(["version", "segment", "generation", "boot_ms", "offset", "timestamp_ms", "type", "detail"])
        for item in records:
            writer.writerow([version, segment, generation, boot_ms, f"0x{item[0]:X}", item[1], item[2], item[3]])
    print(f"version={version} segment={segment} records={len(records)} output={output}")


if __name__ == "__main__":
    main()
