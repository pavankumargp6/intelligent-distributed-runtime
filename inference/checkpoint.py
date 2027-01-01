"""Fixed-shape, digest-pinned model checkpoint format (no pickle or execution)."""
import argparse
import hashlib
import hmac
import json
import math
from pathlib import Path
import re
import struct
from dataclasses import dataclass

MAGIC = b"IDRMLP1\n"
WEIGHT_COUNT = 2632
PAYLOAD_BYTES = WEIGHT_COUNT * 4
FILE_BYTES = len(MAGIC) + PAYLOAD_BYTES
MAX_JSON_BYTES = 256 * 1024
MAX_ABS_WEIGHT = 4


@dataclass(frozen=True)
class Checkpoint:
    payload: bytes
    sha256: str


def validate_payload(payload):
    if len(payload) != PAYLOAD_BYTES:
        raise ValueError("invalid checkpoint size")
    values = struct.unpack(f"<{WEIGHT_COUNT}f", payload)
    if any(not math.isfinite(v) or abs(v) > MAX_ABS_WEIGHT for v in values):
        raise ValueError("invalid checkpoint weight")


def load_checkpoint(path, expected_sha256):
    if not isinstance(expected_sha256, str) or not re.fullmatch(r"[0-9a-f]{64}", expected_sha256):
        raise ValueError("expected lowercase SHA-256 digest")
    # Read the exact bounded snapshot once. The same bytes are hashed,
    # validated and sent to the native engine (no path re-open).
    with open(path, "rb") as stream:
        raw = stream.read(FILE_BYTES + 1)
    if len(raw) != FILE_BYTES or not raw.startswith(MAGIC):
        raise ValueError("invalid checkpoint format or size")
    actual = hashlib.sha256(raw).hexdigest()
    if not hmac.compare_digest(actual, expected_sha256):
        raise ValueError("checkpoint SHA-256 mismatch")
    payload = raw[len(MAGIC):]
    validate_payload(payload)
    return Checkpoint(payload, actual)


def encode_checkpoint(values):
    if not isinstance(values, list) or len(values) != WEIGHT_COUNT:
        raise ValueError("expected 2632 weights")
    if any(type(v) not in (int, float) or not -MAX_ABS_WEIGHT <= v <= MAX_ABS_WEIGHT
           for v in values):
        raise ValueError("weights must be finite numbers within [-4,4]")
    return MAGIC + struct.pack(f"<{WEIGHT_COUNT}f", *values)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--weights-json", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    with args.weights_json.open("rb") as stream:
        data = stream.read(MAX_JSON_BYTES + 1)
    if len(data) > MAX_JSON_BYTES:
        parser.error("weight JSON exceeds size limit")
    raw = encode_checkpoint(json.loads(data))
    with args.output.open("xb") as stream:
        stream.write(raw)
    print(hashlib.sha256(raw).hexdigest())


if __name__ == "__main__":
    main()
