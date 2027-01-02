"""Emit a versioned immutable ConfigMap for a trusted, digest-pinned checkpoint."""
import argparse
import base64
import json
import re

from checkpoint import MAGIC, load_checkpoint


def manifest(path, sha256, name):
    if not re.fullmatch(r"[a-z0-9]([-a-z0-9]*[a-z0-9])?", name) or len(name) > 63:
        raise ValueError("invalid ConfigMap name")
    checkpoint = load_checkpoint(path, sha256)
    # Use the verified snapshot, not a second file read.
    return {
        "apiVersion": "v1",
        "kind": "ConfigMap",
        "metadata": {
            "name": name,
            "annotations": {"idr.example/model-sha256": checkpoint.sha256},
        },
        "immutable": True,
        "binaryData": {"model.idr": base64.b64encode(MAGIC + checkpoint.payload).decode("ascii")},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--checkpoint", required=True)
    parser.add_argument("--sha256", required=True)
    parser.add_argument("--name", required=True)
    args = parser.parse_args()
    try:
        print(json.dumps(manifest(args.checkpoint, args.sha256, args.name)))
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
