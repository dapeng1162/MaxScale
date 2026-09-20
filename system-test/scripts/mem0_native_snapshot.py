#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import os
import sqlite3
import subprocess
import sys
from pathlib import Path
from typing import Any


def normalize_scalar(value: Any) -> Any:
    if value in (None, ""):
        return None
    if isinstance(value, bytes):
        return value.decode()
    return value


def normalize_payload(payload: Any) -> dict:
    if isinstance(payload, str):
        payload = json.loads(payload)
    if payload is None:
        payload = {}
    return dict(payload)


def run_psql(conninfo: str, query: str) -> str:
    cmd = [
        "psql",
        conninfo,
        "-X",
        "-q",
        "-t",
        "-A",
        "-v",
        "ON_ERROR_STOP=1",
        "-P",
        "pager=off",
        "-c",
        query,
    ]
    env = os.environ.copy()
    env.setdefault("PGCONNECT_TIMEOUT", "10")
    result = subprocess.run(cmd, text=True, capture_output=True, env=env)
    if result.returncode != 0:
        raise SystemExit((result.stderr or result.stdout).strip())
    return result.stdout.strip()


def fetch_pg_rows(conninfo: str, query: str) -> list[dict]:
    wrapped = f"SELECT COALESCE(json_agg(row_to_json(t)), '[]'::json) FROM ({query}) AS t"
    raw = run_psql(conninfo, wrapped)
    if not raw:
        return []
    return json.loads(raw)


def find_pg_table_schema(conninfo: str, table_name: str) -> str | None:
    rows = fetch_pg_rows(
        conninfo,
        "SELECT table_schema, table_name "
        "FROM information_schema.tables "
        f"WHERE table_name = '{table_name}' "
        "ORDER BY CASE WHEN table_schema = 'public' THEN 0 ELSE 1 END, table_schema ASC",
    )
    if not rows:
        return None
    return rows[0]["table_schema"]


def pg_table_exists(conninfo: str, schema_name: str, table_name: str) -> bool:
    rows = fetch_pg_rows(
        conninfo,
        "SELECT 1 AS present "
        "FROM information_schema.tables "
        f"WHERE table_schema = '{schema_name}' AND table_name = '{table_name}'",
    )
    return bool(rows)


def fetch_sqlite_rows(db_path: Path, query: str) -> list[dict]:
    conn = sqlite3.connect(db_path)
    conn.row_factory = sqlite3.Row
    try:
        cur = conn.execute(query)
        return [dict(row) for row in cur.fetchall()]
    finally:
        conn.close()


def canonical_scope(payload: dict, fallback: dict | None = None) -> dict:
    fallback = fallback or {}
    return {
        "user_id": normalize_scalar(payload.get("user_id") or fallback.get("user_id")),
        "agent_id": normalize_scalar(payload.get("agent_id") or fallback.get("agent_id")),
        "run_id": normalize_scalar(payload.get("run_id") or fallback.get("run_id")),
        "app_id": normalize_scalar(payload.get("app_id") or fallback.get("app_id")),
    }


def canonical_metadata(payload: dict) -> dict | None:
    ignored_keys = {
        "data",
        "memory",
        "hash",
        "user_id",
        "agent_id",
        "run_id",
        "app_id",
        "actor_id",
        "role",
        "memory_type",
        "created_at",
        "updated_at",
        "text_lemmatized",
    }

    explicit = payload.get("metadata")
    if explicit is not None:
        metadata = {
            key: normalize_scalar(value)
            for key, value in normalize_payload(explicit).items()
            if key not in ignored_keys and normalize_scalar(value) is not None
        }
    else:
        metadata = {
            key: normalize_scalar(value)
            for key, value in payload.items()
            if key not in ignored_keys and normalize_scalar(value) is not None
        }

    return metadata or None


def canonical_memory_row(payload: dict, fallback_scope: dict | None = None) -> dict:
    return {
        "memory": normalize_scalar(payload.get("data") or payload.get("memory")),
        "scope": canonical_scope(payload, fallback_scope),
        "role": normalize_scalar(payload.get("role")),
        "actor_id": normalize_scalar(payload.get("actor_id")),
        "memory_type": normalize_scalar(payload.get("memory_type") or "semantic"),
        "hash": normalize_scalar(payload.get("hash")),
        "created_at_present": payload.get("created_at") not in (None, ""),
        "metadata": canonical_metadata(payload),
    }


def canonical_history_row(row: dict, payload: dict | None = None, fallback_scope: dict | None = None) -> dict:
    payload = payload or {}
    return {
        "event": normalize_scalar(row.get("event")),
        "memory": normalize_scalar(row.get("new_memory") or row.get("old_memory") or payload.get("data") or payload.get("memory")),
        "old_memory": normalize_scalar(row.get("old_memory")),
        "new_memory": normalize_scalar(row.get("new_memory")),
        "scope": canonical_scope({**payload, **row}, fallback_scope),
        "role": normalize_scalar(row.get("role") or payload.get("role")),
        "actor_id": normalize_scalar(row.get("actor_id") or payload.get("actor_id")),
        "created_at_present": row.get("created_at") not in (None, ""),
    }


def sort_key(row: dict) -> tuple:
    return (
        row.get("memory") or "",
        row.get("event") or "",
        json.dumps(row.get("scope", {}), sort_keys=True),
        row.get("role") or "",
        row.get("actor_id") or "",
    )


def load_a_snapshot(conninfo: str, history_db_path: Path, collection_name: str, fallback_scope: dict | None = None) -> dict:
    vector_schema = find_pg_table_schema(conninfo, collection_name)
    if vector_schema is None:
        raise SystemExit(f"could not find PG table for A vector collection '{collection_name}'")
    vector_rows = fetch_pg_rows(
        conninfo,
        f"SELECT id::text AS memory_id, payload FROM {vector_schema}.{collection_name} "
        f"ORDER BY (payload->>'created_at') ASC, id ASC",
    )
    payload_by_memory_id = {}
    for row in vector_rows:
        payload_by_memory_id[row["memory_id"]] = normalize_payload(row["payload"])

    history_rows = fetch_sqlite_rows(
        history_db_path,
        "SELECT memory_id, old_memory, new_memory, event, created_at, updated_at, is_deleted, actor_id, role "
        "FROM history ORDER BY created_at ASC, updated_at ASC, memory_id ASC",
    )

    vector_snapshot = sorted(
        [canonical_memory_row(payload, fallback_scope) for payload in payload_by_memory_id.values()],
        key=sort_key,
    )

    history_snapshot = sorted(
        [
            canonical_history_row(row, payload_by_memory_id.get(row["memory_id"]), fallback_scope)
            for row in history_rows
        ],
        key=sort_key,
    )

    return {
        "backend": "a",
        "counts": {"vector": len(vector_snapshot), "history": len(history_snapshot)},
        "vector": vector_snapshot,
        "history": history_snapshot,
    }


def load_b_snapshot(conninfo: str) -> dict:
    vector_schema = "mxs_mem0"
    history_schema = "mxs_mem0"
    if not pg_table_exists(conninfo, vector_schema, "memories"):
        raise SystemExit("could not find PG table for B vector collection 'mxs_mem0.memories'")
    if not pg_table_exists(conninfo, history_schema, "memory_history"):
        raise SystemExit("could not find PG table for B history collection 'mxs_mem0.memory_history'")
    vector_rows = fetch_pg_rows(
        conninfo,
        "SELECT id::text AS memory_id, "
        "jsonb_build_object("
        "  'data', memory,"
        "  'hash', hash,"
        "  'user_id', user_id,"
        "  'agent_id', agent_id,"
        "  'run_id', run_id,"
        "  'app_id', app_id,"
        "  'actor_id', actor_id,"
        "  'role', role,"
        "  'memory_type', memory_type,"
        "  'created_at', created_at::text,"
        "  'updated_at', updated_at::text,"
        "  'metadata', metadata::text"
        ") AS payload "
        f"FROM {vector_schema}.memories AS m ORDER BY created_at ASC, id ASC",
    )
    payload_by_memory_id = {}
    for row in vector_rows:
        payload_by_memory_id[row["memory_id"]] = normalize_payload(row["payload"])

    history_rows = fetch_pg_rows(
        conninfo,
        "SELECT memory_id::text AS memory_id, event, old_memory, new_memory, user_id, agent_id, run_id, app_id, "
        "actor_id, role, created_at "
        f"FROM {history_schema}.memory_history ORDER BY created_at ASC, id ASC",
    )

    vector_snapshot = sorted(
        [canonical_memory_row(payload) for payload in payload_by_memory_id.values()],
        key=sort_key,
    )

    history_snapshot = sorted(
        [
            canonical_history_row(row, payload_by_memory_id.get(row["memory_id"]))
            for row in history_rows
        ],
        key=sort_key,
    )

    return {
        "backend": "b",
        "counts": {"vector": len(vector_snapshot), "history": len(history_snapshot)},
        "vector": vector_snapshot,
        "history": history_snapshot,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Export a canonical mem0 snapshot.")
    parser.add_argument("--backend", choices=("a", "b"), required=True)
    parser.add_argument("--pg-connection-string", required=True)
    parser.add_argument("--history-db-path", type=Path)
    parser.add_argument("--collection-name", default="memories")
    parser.add_argument("--scenario", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    fallback_scope = None
    if args.scenario and args.scenario.exists():
        scenario = json.loads(args.scenario.read_text())
        fallback_scope = {
            "user_id": scenario.get("user_id"),
            "agent_id": scenario.get("agent_id"),
            "run_id": scenario.get("run_id"),
            "app_id": scenario.get("app_id"),
        }

    if args.backend == "a":
        if args.history_db_path is None:
            raise SystemExit("--history-db-path is required for backend a")
        snapshot = load_a_snapshot(args.pg_connection_string, args.history_db_path, args.collection_name, fallback_scope)
    else:
        snapshot = load_b_snapshot(args.pg_connection_string)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(snapshot, indent=2, sort_keys=True))
    print(json.dumps({"status": "ok", "backend": args.backend, "vector": snapshot["counts"]["vector"], "history": snapshot["counts"]["history"]}, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
