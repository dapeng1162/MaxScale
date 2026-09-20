#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import os
import re
import signal
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path


DEFAULT_DATASET = Path("/tmp/locomo/data/locomo10.json")
DEFAULT_OUTPUT_ROOT = Path("/workspaces/maxscale/.build/mem0_locomo")
DEFAULT_POLL_SECONDS = 60
DEFAULT_STALE_SECONDS = 30 * 60
DEFAULT_REPAIR_QUIET_SECONDS = 3 * 60
DEFAULT_RELAUNCH_COOLDOWN_SECONDS = 10 * 60
DEFAULT_INCIDENT_COOLDOWN_SECONDS = 30 * 60
DEFAULT_MAX_RELAUNCHES_PER_PENDING_SET = 3
GRAPH_NAME = "mem0_graph"
RELAUNCH_ENV_KEYS = [
    "MEM0_LLM_API_KEY",
    "DEEPSEEK_API_KEY",
    "OPENAI_API_KEY",
    "PG_BACKEND_HOST",
    "PG_MASTER_PORT",
    "PG_REPLICA_PORT",
    "PG_BACKEND_USER",
    "PG_BACKEND_PASSWORD",
    "PG_BACKEND_DATABASE",
]

VALUE_FLAGS = {
    "--run-id",
    "--dataset-path",
    "--output-root",
    "--shard-size",
    "--shard-start",
    "--shard-count",
    "--parallel-shards",
    "--pg-database",
    "--pg-database-prefix",
}
BOOL_FLAGS = {
    "--full-dataset",
}


def utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%SZ")


def now_ts() -> float:
    return time.time()


def log(message: str) -> None:
    print(f"[{utc_now()}] {message}", flush=True)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Sidecar watchdog for sharded LoCoMo runs.")
    parser.add_argument("--run-id", required=True)
    parser.add_argument("--dataset-path", type=Path, default=DEFAULT_DATASET)
    parser.add_argument("--output-root", type=Path, default=DEFAULT_OUTPUT_ROOT)
    parser.add_argument("--poll-seconds", type=int, default=DEFAULT_POLL_SECONDS)
    parser.add_argument("--stale-seconds", type=int, default=DEFAULT_STALE_SECONDS)
    parser.add_argument("--repair-quiet-seconds", type=int, default=DEFAULT_REPAIR_QUIET_SECONDS)
    parser.add_argument("--relaunch-cooldown-seconds", type=int, default=DEFAULT_RELAUNCH_COOLDOWN_SECONDS)
    parser.add_argument("--incident-cooldown-seconds", type=int, default=DEFAULT_INCIDENT_COOLDOWN_SECONDS)
    parser.add_argument("--max-relaunches-per-pending-set", type=int, default=DEFAULT_MAX_RELAUNCHES_PER_PENDING_SET)
    parser.add_argument("--once", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    return parser.parse_args()


def read_json(path: Path) -> dict | list | None:
    if not path.exists():
        return None
    return json.loads(path.read_text())


def write_json(path: Path, payload: dict | list) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = path.with_suffix(path.suffix + ".tmp")
    tmp_path.write_text(json.dumps(payload, indent=2) + "\n")
    tmp_path.replace(path)


def parse_iso8601(value: str | None) -> float | None:
    if not value:
        return None
    return datetime.fromisoformat(value.replace("Z", "+00:00")).timestamp()


def format_ts(timestamp: float | None) -> str | None:
    if timestamp is None:
        return None
    return datetime.fromtimestamp(timestamp, timezone.utc).strftime("%Y-%m-%d %H:%M:%SZ")


def list_process_argv() -> list[tuple[int, list[str]]]:
    processes: list[tuple[int, list[str]]] = []
    for proc_dir in Path("/proc").iterdir():
        if not proc_dir.name.isdigit():
            continue
        try:
            raw = (proc_dir / "cmdline").read_bytes()
        except OSError:
            continue
        if not raw:
            continue
        argv = [part.decode("utf-8", errors="replace") for part in raw.split(b"\0") if part]
        processes.append((int(proc_dir.name), argv))
    return processes


def read_process_cwd(pid: int) -> str | None:
    try:
        return os.readlink(f"/proc/{pid}/cwd")
    except OSError:
        return None


def read_process_env(pid: int) -> dict[str, str]:
    try:
        raw = Path(f"/proc/{pid}/environ").read_bytes()
    except OSError:
        return {}
    env = {}
    for part in raw.split(b"\0"):
        if not part or b"=" not in part:
            continue
        key, value = part.split(b"=", 1)
        decoded_key = key.decode("utf-8", errors="replace")
        if decoded_key in RELAUNCH_ENV_KEYS:
            env[decoded_key] = value.decode("utf-8", errors="replace")
    return env


def find_flag(argv: list[str], flag: str) -> str | None:
    for index, token in enumerate(argv[:-1]):
        if token == flag:
            return argv[index + 1]
    return None


def has_flag(argv: list[str], flag: str) -> bool:
    return flag in argv


def parse_runner_options(argv: list[str]) -> dict[str, object]:
    options: dict[str, object] = {}
    for flag in BOOL_FLAGS:
        if has_flag(argv, flag):
            options[flag] = True
    for flag in VALUE_FLAGS:
        value = find_flag(argv, flag)
        if value is not None:
            options[flag] = value
    return options


def load_conversation_count(dataset_path: Path) -> int:
    payload = read_json(dataset_path)
    if not isinstance(payload, list):
        raise RuntimeError(f"Dataset is not a JSON list: {dataset_path}")
    return len(payload)


def build_shard_specs(total_conversations: int, shard_size: int) -> list[tuple[int, int, int]]:
    specs = []
    shard_index = 0
    for conversation_offset in range(0, total_conversations, shard_size):
        conversation_count = min(shard_size, total_conversations - conversation_offset)
        specs.append((shard_index, conversation_offset, conversation_count))
        shard_index += 1
    return specs


def shard_dir_name(shard_index: int, conversation_offset: int, conversation_count: int) -> str:
    end_index = conversation_offset + conversation_count - 1
    return f"shard-{shard_index:02d}-{conversation_offset:02d}-{end_index:02d}"


def sanitize_prefix(value: str) -> str:
    prefix = re.sub(r"[^A-Za-z0-9_]", "_", value)
    if not re.match(r"[A-Za-z_]", prefix):
        prefix = "mem0_" + prefix
    prefix = re.sub(r"_+", "_", prefix).strip("_") or "mem0_locomo"
    return prefix


def shard_database_name(prefix: str | None, run_id: str, pg_database: str, shard_size: int, shard_index: int) -> str:
    if shard_size <= 0:
        return pg_database
    base = sanitize_prefix(prefix or run_id)
    suffix = f"_{shard_index:02d}"
    return (base[: 63 - len(suffix)] + suffix).lower()


def runner_key(spec: dict[str, object]) -> str:
    return f"{spec['shard_start']}:{spec['shard_count']}:{spec['parallel_shards']}"


def parse_runner_spec(argv: list[str], default_dataset: Path, default_output_root: Path) -> dict[str, object] | None:
    if not any(token.endswith("mem0_locomo_runner.py") for token in argv):
        return None

    options = parse_runner_options(argv)
    run_id = str(options.get("--run-id") or "")
    if not run_id:
        return None

    dataset_path = Path(str(options.get("--dataset-path") or default_dataset))
    output_root = Path(str(options.get("--output-root") or default_output_root))
    shard_size = int(str(options.get("--shard-size") or "0"))
    shard_start = int(str(options.get("--shard-start") or "0"))
    shard_count_value = options.get("--shard-count")
    shard_count = int(str(shard_count_value)) if shard_count_value is not None else None
    parallel_shards = int(str(options.get("--parallel-shards") or "1"))
    pg_database = str(options.get("--pg-database") or os.getenv("PG_BACKEND_DATABASE", "test"))
    pg_database_prefix = options.get("--pg-database-prefix")
    total_conversations = load_conversation_count(dataset_path)

    shard_specs = build_shard_specs(total_conversations, shard_size)
    shard_specs = shard_specs[shard_start:]
    if shard_count is not None:
        shard_specs = shard_specs[:shard_count]

    owned_shards = [shard_index for shard_index, _, _ in shard_specs]
    shard_map = {
        shard_index: {
            "conversation_offset": conversation_offset,
            "conversation_count": conversation_count,
            "dir_name": shard_dir_name(shard_index, conversation_offset, conversation_count),
        }
        for shard_index, conversation_offset, conversation_count in shard_specs
    }

    spec = {
        "argv": argv,
        "run_id": run_id,
        "dataset_path": str(dataset_path),
        "output_root": str(output_root),
        "shard_size": shard_size,
        "shard_start": shard_start,
        "shard_count": len(shard_specs) if shard_count is None else shard_count,
        "parallel_shards": parallel_shards,
        "pg_database": pg_database,
        "pg_database_prefix": str(pg_database_prefix) if pg_database_prefix is not None else None,
        "owned_shards": owned_shards,
        "shard_map": shard_map,
    }
    spec["key"] = runner_key(spec)
    return spec


def discover_live_runners(args: argparse.Namespace) -> dict[str, dict[str, object]]:
    discovered: dict[str, dict[str, object]] = {}
    for pid, argv in list_process_argv():
        spec = parse_runner_spec(argv, args.dataset_path, args.output_root)
        if spec is None or spec["run_id"] != args.run_id:
            continue
        key = str(spec["key"])
        entry = discovered.setdefault(key, dict(spec))
        entry.setdefault("live_pids", [])
        entry["live_pids"].append(pid)
        entry.setdefault("cwd", read_process_cwd(pid))
        entry.setdefault("launch_env", read_process_env(pid))
    return discovered


def discover_active_shard_processes(run_root: Path) -> dict[int, list[dict[str, object]]]:
    active: dict[int, list[dict[str, object]]] = {}
    run_prefix = str(run_root / "shards") + os.sep
    pattern = re.compile(r"/shard-(\d+)-\d+-\d+/locomo_eval\.json$")
    for pid, argv in list_process_argv():
        if not any(token.endswith("run_experiments.py") for token in argv):
            continue
        data_path = find_flag(argv, "--data_path")
        if not data_path or not data_path.startswith(run_prefix):
            continue
        match = pattern.search(data_path)
        if not match:
            continue
        shard_index = int(match.group(1))
        method = find_flag(argv, "--method") or "unknown"
        active.setdefault(shard_index, []).append({"pid": pid, "method": method})
    return active


def query_shard_counts(database_name: str) -> dict[str, int] | None:
    host = os.getenv("PG_BACKEND_HOST", "127.0.0.1")
    port = os.getenv("PG_MASTER_PORT", "5432")
    user = os.getenv("PG_BACKEND_USER", "test")
    password = os.getenv("PG_BACKEND_PASSWORD", "test")
    env = dict(os.environ)
    env["PGPASSWORD"] = password
    query = (
        "select "
        "(select count(*) from mxs_mem0.memory_history),"
        "(select count(*) from mxs_mem0.memories),"
        "(select count(*) from mem0_graph.\"Mem0GraphEntry\");"
    )
    result = subprocess.run(
        ["psql", "-h", host, "-p", port, "-U", user, "-d", database_name, "-Atqc", query],
        env=env,
        check=False,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        return None
    values = result.stdout.strip().split("|")
    if len(values) != 3:
        return None
    return {
        "memory_history": int(values[0]),
        "memories": int(values[1]),
        "graph_entries": int(values[2]),
    }


def shard_root_for(spec: dict[str, object], run_root: Path, shard_index: int) -> Path:
    shard_map = spec["shard_map"]
    shard_meta = shard_map[str(shard_index)] if isinstance(next(iter(shard_map.keys())), str) else shard_map[shard_index]
    return run_root / "shards" / str(shard_meta["dir_name"])


def shard_is_complete(shard_root: Path) -> bool:
    report_path = shard_root / "run_report.json"
    report = read_json(report_path)
    if not isinstance(report, dict):
        return False
    search_results_path = Path(str(report["search_results_path"]))
    official_scores_path = Path(str(report["official_scores_path"]))
    return search_results_path.exists() and official_scores_path.exists()


def latest_results_mtime(shard_root: Path) -> float | None:
    results_dir = shard_root / "results"
    if not results_dir.exists():
        return None
    mtimes = [path.stat().st_mtime for path in results_dir.rglob("*") if path.is_file()]
    if not mtimes:
        return None
    return max(mtimes)


def load_state(state_path: Path) -> dict[str, object]:
    payload = read_json(state_path)
    if isinstance(payload, dict):
        return payload
    return {"runner_specs": {}, "shards": {}, "incidents": {}}


def emit_incident(
    state: dict[str, object],
    incidents_path: Path,
    args: argparse.Namespace,
    incident_key: str,
    message: str,
) -> None:
    incidents = state.setdefault("incidents", {})
    incident_state = incidents.get(incident_key, {})
    last_logged_ts = parse_iso8601(incident_state.get("last_logged_ts"))
    if last_logged_ts is not None and now_ts() - last_logged_ts < args.incident_cooldown_seconds:
        return
    incidents[incident_key] = {"last_logged_ts": utc_now(), "message": message}
    incidents_path.parent.mkdir(parents=True, exist_ok=True)
    with incidents_path.open("a") as fh:
        fh.write(json.dumps({"ts": utc_now(), "key": incident_key, "message": message}) + "\n")
    log(message)


def merge_runner_specs(
    state: dict[str, object],
    live_specs: dict[str, dict[str, object]],
) -> dict[str, dict[str, object]]:
    runner_specs = state.setdefault("runner_specs", {})
    merged: dict[str, dict[str, object]] = {}
    for key, spec in runner_specs.items():
        if isinstance(spec, dict):
            merged[key] = dict(spec)
    for key, spec in live_specs.items():
        merged[key] = {
            **merged.get(key, {}),
            **spec,
            "last_seen_ts": utc_now(),
            "last_seen_pids": spec["live_pids"],
        }
    state["runner_specs"] = merged
    return merged


def update_shard_progress(
    state: dict[str, object],
    shard_index: int,
    counts: dict[str, int] | None,
    complete: bool,
    results_mtime: float | None,
) -> dict[str, object]:
    shards = state.setdefault("shards", {})
    shard_state = dict(shards.get(str(shard_index), {}))
    progress = False

    if counts is not None and counts != shard_state.get("last_counts"):
        shard_state["last_counts"] = counts
        progress = True

    if results_mtime is not None and results_mtime != shard_state.get("last_results_mtime"):
        shard_state["last_results_mtime"] = results_mtime
        progress = True

    if complete and not shard_state.get("complete"):
        shard_state["complete"] = True
        progress = True
    elif not complete:
        shard_state["complete"] = False

    if progress:
        shard_state["last_progress_ts"] = utc_now()

    shards[str(shard_index)] = shard_state
    return shard_state


def newest_progress_ts(state: dict[str, object], shard_indices: list[int]) -> float | None:
    newest = None
    shards = state.get("shards", {})
    for shard_index in shard_indices:
        shard_state = shards.get(str(shard_index), {})
        ts = parse_iso8601(shard_state.get("last_progress_ts"))
        if ts is None:
            continue
        newest = ts if newest is None else max(newest, ts)
    return newest


def pending_owned_shards(
    spec: dict[str, object],
    shard_status: dict[int, dict[str, object]],
) -> list[int]:
    return [
        shard_index
        for shard_index in spec["owned_shards"]
        if not bool(shard_status.get(shard_index, {}).get("complete"))
    ]


def pending_signature(shard_indices: list[int]) -> str:
    return ",".join(str(shard_index) for shard_index in sorted(shard_indices))


def active_owned_pids(
    spec: dict[str, object],
    active_shards: dict[int, list[dict[str, object]]],
) -> list[int]:
    pids: list[int] = []
    for shard_index in spec["owned_shards"]:
        for process in active_shards.get(shard_index, []):
            pids.append(int(process["pid"]))
    return pids


def relaunch_allowed(
    args: argparse.Namespace,
    spec: dict[str, object],
    state: dict[str, object],
    shard_status: dict[int, dict[str, object]],
    active_shards: dict[int, list[dict[str, object]]],
) -> tuple[bool, str]:
    pending_shards = pending_owned_shards(spec, shard_status)
    if not pending_shards:
        return False, "all owned shards complete"
    if int(spec.get("relaunch_count", 0)) >= args.max_relaunches_per_pending_set:
        return False, "relaunch limit reached for current pending shards"
    if spec.get("live_pids"):
        return False, "owner runner still alive"
    if active_owned_pids(spec, active_shards):
        return False, "owned shard workers still alive"

    last_progress_ts = newest_progress_ts(state, pending_shards)
    if last_progress_ts is not None and now_ts() - last_progress_ts < args.repair_quiet_seconds:
        return False, "recent progress observed"

    last_relaunch_ts = parse_iso8601(spec.get("last_relaunch_ts"))
    if last_relaunch_ts is not None and now_ts() - last_relaunch_ts < args.relaunch_cooldown_seconds:
        return False, "relaunch cooldown active"
    return True, "safe to relaunch"


def relaunch_runner(
    run_root: Path,
    spec: dict[str, object],
    dry_run: bool,
) -> int | None:
    log_dir = run_root / "watchdog"
    log_dir.mkdir(parents=True, exist_ok=True)
    log_path = log_dir / f"relaunch-{spec['key'].replace(':', '_')}.log"
    if dry_run:
        log(f"[dry-run] would relaunch runner key={spec['key']} argv={' '.join(spec['argv'])}")
        return None
    child_env = dict(os.environ)
    child_env.update(spec.get("launch_env", {}))
    with log_path.open("a") as fh:
        process = subprocess.Popen(
            spec["argv"],
            stdout=fh,
            stderr=subprocess.STDOUT,
            preexec_fn=os.setsid,
            cwd=spec.get("cwd") or str(run_root.parent.parent),
            env=child_env,
        )
    log(f"relaunched runner key={spec['key']} pid={process.pid}")
    return process.pid


def collect_shard_status(
    args: argparse.Namespace,
    run_root: Path,
    runner_specs: dict[str, dict[str, object]],
    active_shards: dict[int, list[dict[str, object]]],
    state: dict[str, object],
) -> dict[int, dict[str, object]]:
    shard_status: dict[int, dict[str, object]] = {}
    owner_by_shard: dict[int, dict[str, object]] = {}

    for spec in runner_specs.values():
        for shard_index in spec["owned_shards"]:
            owner_by_shard[shard_index] = spec

    for shard_index, owner in owner_by_shard.items():
        shard_root = shard_root_for(owner, run_root, shard_index)
        complete = shard_is_complete(shard_root)
        database_name = shard_database_name(
            owner.get("pg_database_prefix"),
            str(owner["run_id"]),
            str(owner["pg_database"]),
            int(owner["shard_size"]),
            shard_index,
        )
        counts = None if complete else query_shard_counts(database_name)
        results_mtime = latest_results_mtime(shard_root)
        shard_state = update_shard_progress(state, shard_index, counts, complete, results_mtime)
        shard_status[shard_index] = {
            "complete": complete,
            "database_name": database_name,
            "counts": counts,
            "active_processes": active_shards.get(shard_index, []),
            "last_progress_ts": shard_state.get("last_progress_ts"),
            "owner_key": owner["key"],
            "shard_root": str(shard_root),
        }
    return shard_status


def record_heartbeat(
    heartbeat_path: Path,
    args: argparse.Namespace,
    runner_specs: dict[str, dict[str, object]],
    shard_status: dict[int, dict[str, object]],
) -> None:
    payload = {
        "ts": utc_now(),
        "run_id": args.run_id,
        "runner_specs": {
            key: {
                "live_pids": spec.get("live_pids", []),
                "owned_shards": spec["owned_shards"],
                "last_relaunch_ts": spec.get("last_relaunch_ts"),
            }
            for key, spec in runner_specs.items()
        },
        "shards": {
            str(shard_index): {
                "complete": status["complete"],
                "database_name": status["database_name"],
                "counts": status["counts"],
                "active_processes": status["active_processes"],
                "last_progress_ts": status["last_progress_ts"],
                "owner_key": status["owner_key"],
            }
            for shard_index, status in sorted(shard_status.items())
        },
    }
    write_json(heartbeat_path, payload)


def aggregate_is_complete(run_root: Path) -> bool:
    aggregate = read_json(run_root / "aggregate_report.json")
    return bool(isinstance(aggregate, dict) and aggregate.get("complete"))


def run_cycle(
    args: argparse.Namespace,
    run_root: Path,
    state_path: Path,
    heartbeat_path: Path,
    incidents_path: Path,
) -> dict[str, object]:
    state = load_state(state_path)
    live_specs = discover_live_runners(args)
    runner_specs = merge_runner_specs(state, live_specs)
    active_shards = discover_active_shard_processes(run_root)
    shard_status = collect_shard_status(args, run_root, runner_specs, active_shards, state)

    for key, spec in runner_specs.items():
        pending_shards = pending_owned_shards(spec, shard_status)
        signature = pending_signature(pending_shards)
        if spec.get("pending_signature") != signature:
            spec["pending_signature"] = signature
            spec["relaunch_count"] = 0

        spec["live_pids"] = sorted(live_specs.get(key, {}).get("live_pids", []))
        allowed, reason = relaunch_allowed(args, spec, state, shard_status, active_shards)
        if allowed:
            pid = relaunch_runner(run_root, spec, args.dry_run)
            spec["last_relaunch_ts"] = utc_now()
            spec["last_relaunch_pid"] = pid
            spec["relaunch_count"] = int(spec.get("relaunch_count", 0)) + (0 if args.dry_run else 1)
        elif pending_shards and not spec.get("live_pids"):
            emit_incident(
                state,
                incidents_path,
                args,
                f"runner:{key}:missing",
                f"runner key={key} missing with pending_shards={pending_shards}, not relaunching: {reason}",
            )
        else:
            last_progress_ts = newest_progress_ts(state, pending_shards)
            if pending_shards and last_progress_ts is not None and now_ts() - last_progress_ts > args.stale_seconds:
                emit_incident(
                    state,
                    incidents_path,
                    args,
                    f"runner:{key}:stalled",
                    f"runner key={key} appears stalled: pending_shards={pending_shards}, live_pids={spec.get('live_pids', [])}",
                )

    state["runner_specs"] = runner_specs
    state["last_cycle_ts"] = utc_now()
    state["aggregate_complete"] = aggregate_is_complete(run_root)
    write_json(state_path, state)
    record_heartbeat(heartbeat_path, args, runner_specs, shard_status)
    return state


def main() -> int:
    args = parse_args()
    run_root = args.output_root / args.run_id
    watchdog_root = run_root / "watchdog"
    state_path = watchdog_root / "watchdog_state.json"
    heartbeat_path = watchdog_root / "heartbeat.json"
    incidents_path = watchdog_root / "incidents.jsonl"

    log("watchdog started")
    while True:
        state = run_cycle(args, run_root, state_path, heartbeat_path, incidents_path)
        if state.get("aggregate_complete"):
            log("run completed; watchdog exiting")
            return 0
        if args.once:
            return 0
        time.sleep(args.poll_seconds)


if __name__ == "__main__":
    raise SystemExit(main())
