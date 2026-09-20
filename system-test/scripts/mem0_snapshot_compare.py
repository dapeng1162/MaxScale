#!/usr/bin/env python3

from __future__ import annotations

import argparse
import difflib
import json
from pathlib import Path


def load_snapshot(path: Path) -> dict:
    return json.loads(path.read_text())


def canonicalize(snapshot: dict) -> dict:
    if "graph" in snapshot:
        return {
            "graph": snapshot.get("graph", []),
        }

    return {
        "counts": snapshot.get("counts", {}),
        "vector": snapshot.get("vector", []),
        "history": snapshot.get("history", []),
        "results": snapshot.get("results", []),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare two canonical mem0 snapshots.")
    parser.add_argument("--left", required=True, type=Path)
    parser.add_argument("--right", required=True, type=Path)
    args = parser.parse_args()

    left = canonicalize(load_snapshot(args.left))
    right = canonicalize(load_snapshot(args.right))

    if left == right:
        print(json.dumps({"status": "ok"}, sort_keys=True))
        return 0

    left_text = json.dumps(left, indent=2, sort_keys=True).splitlines(keepends=True)
    right_text = json.dumps(right, indent=2, sort_keys=True).splitlines(keepends=True)
    diff = "".join(difflib.unified_diff(left_text, right_text, fromfile=str(args.left), tofile=str(args.right)))
    print(diff, end="")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
