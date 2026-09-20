#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path

import httpx


MEM0_ROOT = Path("/workspaces/mem0")
if str(MEM0_ROOT) not in sys.path:
    sys.path.insert(0, str(MEM0_ROOT))

os.environ.setdefault("MEM0_TELEMETRY", "false")

from mem0 import MemoryClient  # noqa: E402


def load_json(path: Path) -> dict:
    return json.loads(path.read_text())


def build_metadata(scenario: dict) -> dict | None:
    metadata = dict(scenario.get("metadata") or {})
    if scenario.get("app_id") is not None:
        metadata["app_id"] = scenario["app_id"]
    return metadata or None


def make_client(host: str, api_key: str) -> MemoryClient:
    return MemoryClient(
        api_key=api_key,
        host=host,
        client=httpx.Client(verify=False, timeout=300, trust_env=False),
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run the mem0wrap B-path add(infer=false) scenario.")
    parser.add_argument("--scenario", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--host", required=True)
    parser.add_argument("--api-key", required=True)
    args = parser.parse_args()

    scenario = load_json(args.scenario)
    messages = scenario.get("messages")
    if not isinstance(messages, list):
        raise SystemExit("scenario.messages must be a list")

    client = make_client(args.host, args.api_key)
    result = client.add(
        messages,
        user_id=scenario.get("user_id"),
        agent_id=scenario.get("agent_id"),
        run_id=scenario.get("run_id"),
        metadata=build_metadata(scenario),
        infer=scenario.get("infer", False),
        memory_type=scenario.get("memory_type"),
        prompt=scenario.get("prompt"),
    )

    if not isinstance(result, dict) or "results" not in result:
        raise SystemExit("mem0wrap add() did not return the expected results payload")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        json.dumps(
            {
                "scenario": scenario,
                "result": result,
            },
            indent=2,
            sort_keys=True,
        )
        + "\n"
    )

    print(json.dumps({"status": "ok", "results": len(result.get("results", []))}, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
