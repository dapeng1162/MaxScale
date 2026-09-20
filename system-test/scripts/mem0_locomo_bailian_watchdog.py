#!/usr/bin/env python3

from __future__ import annotations

import json
import os
import signal
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path


RUNNER = Path("/workspaces/maxscale/system-test/scripts/mem0_locomo_runner.py")
DATASET = Path("/tmp/locomo/data/locomo10.json")
OUTPUT_ROOT = Path("/workspaces/maxscale/.build/mem0_locomo")
DEFAULT_POLL_SECONDS = 60

MODEL_RUNS = [
    {
        "name": "qwen",
        "run_id": "bailian-qwen-full-sharded",
        "llm_model": "qwen3.6-plus",
        "llm_extra_body": '{"enable_thinking":false}',
        "answer_extra_body": '{"enable_thinking":false}',
    },
    {
        "name": "kimi",
        "run_id": "bailian-kimi-full-sharded",
        "llm_model": "kimi-k2.5",
    },
    {
        "name": "minimax",
        "run_id": "bailian-minimax-full-sharded",
        "llm_model": "MiniMax-M2.5",
    },
    {
        "name": "glm",
        "run_id": "bailian-glm-full-sharded",
        "llm_model": "glm-5.1",
    },
]


def utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%SZ")


def log(message: str) -> None:
    print(f"[{utc_now()}] {message}", flush=True)


def load_json(path: Path) -> dict | None:
    if not path.exists():
        return None
    return json.loads(path.read_text())


def run_root(run_id: str) -> Path:
    return OUTPUT_ROOT / run_id


def aggregate_path(run_id: str) -> Path:
    return run_root(run_id) / "aggregate_report.json"


def shard_report_paths(run_id: str) -> list[Path]:
    return sorted((run_root(run_id) / "shards").glob("*/run_report.json"))


def count_completed_conversations(run_id: str) -> int:
    completed = set()
    for report_path in shard_report_paths(run_id):
        report = load_json(report_path)
        if report is None:
            continue
        offset = int(report["conversation_offset"])
        count = int(report["conversation_count"])
        for index in range(offset, offset + count):
            completed.add(index)
    return len(completed)


def is_complete(run_id: str) -> bool:
    aggregate = load_json(aggregate_path(run_id))
    return bool(aggregate and aggregate.get("complete"))


def runner_pids(run_id: str) -> list[int]:
    result = subprocess.run(
        ["pgrep", "-f", f"mem0_locomo_runner.py --run-id {run_id}"],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        return []
    return [int(line) for line in result.stdout.splitlines() if line.strip()]


def build_command(config: dict[str, str]) -> list[str]:
    api_key = os.getenv("BAILIAN_API_KEY", "").strip()
    if not api_key:
        raise RuntimeError("BAILIAN_API_KEY is required for the Bailian watchdog")

    cmd = [
        sys.executable,
        str(RUNNER),
        "--run-id",
        config["run_id"],
        "--full-dataset",
        "--shard-size",
        "1",
        "--llm-base-url",
        "https://dashscope.aliyuncs.com/compatible-mode/v1",
        "--llm-api-key",
        api_key,
        "--llm-model",
        config["llm_model"],
        "--embedding-base-url",
        "https://dashscope.aliyuncs.com/compatible-mode/v1",
        "--embedding-api-key",
        api_key,
        "--embedding-model",
        "text-embedding-v4",
        "--embedding-dimensions",
        "1024",
        "--dataset-path",
        str(DATASET),
        "--top-k",
        "15",
        "--provider-timeout",
        "180s",
        "--skip-legacy-evals",
    ]

    llm_extra_body = config.get("llm_extra_body", "")
    if llm_extra_body:
        cmd.extend(["--llm-extra-body", llm_extra_body])

    answer_extra_body = config.get("answer_extra_body", "")
    if answer_extra_body:
        cmd.extend(["--answer-extra-body", answer_extra_body])

    return cmd


def launch_runner(config: dict[str, str]) -> int:
    root = run_root(config["run_id"])
    root.mkdir(parents=True, exist_ok=True)
    log_path = root / "runner.log"
    with log_path.open("a") as fh:
        process = subprocess.Popen(
            build_command(config),
            stdout=fh,
            stderr=subprocess.STDOUT,
            preexec_fn=os.setsid,
        )
    log(f"started {config['name']} runner pid={process.pid}")
    return process.pid


def stop_runner(run_id: str) -> None:
    for pid in runner_pids(run_id):
        try:
            os.killpg(pid, signal.SIGTERM)
        except ProcessLookupError:
            continue


def monitor_model(config: dict[str, str], poll_seconds: int) -> None:
    name = config["name"]
    run_id = config["run_id"]
    total_conversations = 10

    while True:
        if is_complete(run_id):
            aggregate = load_json(aggregate_path(run_id)) or {}
            score = aggregate.get("official_summary", {}).get("overall_score")
            log(f"{name} completed: overall_score={score}")
            return

        pids = runner_pids(run_id)
        completed = count_completed_conversations(run_id)

        if pids:
            log(f"{name} running: completed_conversations={completed}/{total_conversations} pids={pids}")
        else:
            log(f"{name} not running: completed_conversations={completed}/{total_conversations}, relaunching")
            launch_runner(config)

        time.sleep(poll_seconds)


def main() -> int:
    poll_seconds = int(os.getenv("LOCOMO_WATCHDOG_POLL_SECONDS", str(DEFAULT_POLL_SECONDS)))
    log("watchdog started")
    for config in MODEL_RUNS:
        monitor_model(config, poll_seconds)
    log("all Bailian models completed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
