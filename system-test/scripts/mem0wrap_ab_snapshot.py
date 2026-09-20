#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
from pathlib import Path

from mem0_native_snapshot import (
    canonical_history_row,
    canonical_memory_row,
    fetch_pg_rows,
    normalize_payload,
    sort_key,
)


def quote_ident(identifier: str) -> str:
    return '"' + identifier.replace('"', '""') + '"'


def load_fallback_scope(path: Path | None) -> dict | None:
    if not path or not path.exists():
        return None

    scenario = json.loads(path.read_text())
    return {
        "user_id": scenario.get("user_id"),
        "agent_id": scenario.get("agent_id"),
        "run_id": scenario.get("run_id"),
        "app_id": scenario.get("app_id"),
    }


def normalize_mem0wrap_payload(payload: object) -> dict:
    normalized = normalize_payload(payload)
    metadata = normalized.get("metadata")
    if isinstance(metadata, dict):
        metadata.pop("text_lemmatized", None)
    normalized.pop("text_lemmatized", None)
    return normalized


def load_mem0wrap_snapshot(conninfo: str, tenant_schema: str, fallback_scope: dict | None = None) -> dict:
    schema = quote_ident(tenant_schema)
    vector_rows = fetch_pg_rows(
        conninfo,
        f"SELECT id::text AS memory_id, payload FROM {schema}.memories ORDER BY id ASC",
    )
    payload_by_memory_id = {
        row["memory_id"]: normalize_mem0wrap_payload(row["payload"])
        for row in vector_rows
    }

    history_rows = fetch_pg_rows(
        conninfo,
        "SELECT memory_id::text AS memory_id, old_memory, new_memory, event, "
        f"created_at, updated_at, is_deleted, actor_id, role FROM {schema}.memory_history "
        "ORDER BY created_at ASC, updated_at ASC, memory_id ASC",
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
        "backend": "mem0wrap",
        "counts": {"vector": len(vector_snapshot), "history": len(history_snapshot)},
        "vector": vector_snapshot,
        "history": history_snapshot,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Export a canonical mem0wrap tenant snapshot.")
    parser.add_argument("--pg-connection-string", required=True)
    parser.add_argument("--tenant-schema", required=True)
    parser.add_argument("--scenario", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    snapshot = load_mem0wrap_snapshot(
        args.pg_connection_string,
        args.tenant_schema,
        load_fallback_scope(args.scenario),
    )
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(snapshot, indent=2, sort_keys=True) + "\n")
    print(
        json.dumps(
            {
                "status": "ok",
                "backend": "mem0wrap",
                "vector": snapshot["counts"]["vector"],
                "history": snapshot["counts"]["history"],
            },
            sort_keys=True,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
