#!/usr/bin/env python3

from __future__ import annotations

import argparse
import contextlib
import json
import os
import subprocess
import sys
import types
from pathlib import Path

import httpx



MEM0_ROOT = Path("/workspaces/mem0")
if str(MEM0_ROOT) not in sys.path:
    sys.path.insert(0, str(MEM0_ROOT))

def load_json(path: Path) -> dict:
    return json.loads(path.read_text())


def sql_literal(value):
    if value is None:
        return "NULL"
    if isinstance(value, bool):
        return "TRUE" if value else "FALSE"
    if isinstance(value, (int, float)):
        return repr(value)
    if hasattr(value, "obj"):
        return sql_literal(value.obj)
    if isinstance(value, (list, tuple)):
        if all(isinstance(item, (int, float)) for item in value):
            return "'" + "[" + ",".join(repr(float(item)) for item in value) + "]'::vector"
        return "ARRAY[" + ", ".join(sql_literal(item) for item in value) + "]"
    if isinstance(value, dict):
        return "'" + json.dumps(value).replace("'", "''") + "'::jsonb"
    return "'" + str(value).replace("'", "''") + "'"


def substitute_sql(sql: str, params) -> str:
    if not params:
        return sql

    parts = sql.split("%s")
    if len(parts) - 1 != len(params):
        raise ValueError(f"placeholder count mismatch for SQL: {sql}")

    rendered = []
    for idx, part in enumerate(parts[:-1]):
        rendered.append(part)
        rendered.append(sql_literal(params[idx]))
    rendered.append(parts[-1])
    return "".join(rendered)


def run_psql(conninfo: str, sql: str, *, rows: bool = False):
    cmd = [
        "psql",
        conninfo,
        "-X",
        "-q",
        "-v",
        "ON_ERROR_STOP=1",
        "-P",
        "pager=off",
    ]
    if rows:
        cmd.extend(["-A", "-t", "-F", "\t"])
    cmd.extend(["-c", sql])

    env = os.environ.copy()
    env.setdefault("PGCONNECT_TIMEOUT", "10")
    result = subprocess.run(cmd, text=True, capture_output=True, env=env)
    if result.returncode != 0:
        raise RuntimeError((result.stderr or result.stdout).strip())

    if not rows:
        return result.stdout

    raw = result.stdout.strip()
    if not raw:
        return []

    data = json.loads(raw)
    if isinstance(data, dict):
        data = [data]
    return [tuple(row.values()) for row in data]


def install_psycopg_shims() -> None:
    class JsonWrapper:
        def __init__(self, obj):
            self.obj = obj

    class FakeCursor:
        def __init__(self, conninfo: str):
            self._conninfo = conninfo
            self._rows = []

        def __enter__(self):
            return self

        def __exit__(self, exc_type, exc, tb):
            return False

        def execute(self, sql, params=None):
            rendered = substitute_sql(sql, params)
            if rendered.lstrip().upper().startswith("SELECT"):
                wrapped = (
                    "SELECT COALESCE(json_agg(row_to_json(t)), '[]'::json) "
                    f"FROM ({rendered}) AS t"
                )
                self._rows = run_psql(self._conninfo, wrapped, rows=True)
            else:
                run_psql(self._conninfo, rendered, rows=False)
                self._rows = []
            return self

        def executemany(self, sql, seq_of_params):
            for params in seq_of_params:
                self.execute(sql, params)
            return self

        def fetchall(self):
            return self._rows

        def fetchone(self):
            return self._rows[0] if self._rows else None

        @property
        def description(self):
            if not self._rows:
                return None
            return [(f"col{idx}",) for idx in range(len(self._rows[0]))]

    class FakeConnection:
        def __init__(self, conninfo: str):
            self._conninfo = conninfo

        def cursor(self):
            return FakeCursor(self._conninfo)

        def commit(self):
            return None

        def rollback(self):
            return None

        def close(self):
            return None

        def __enter__(self):
            return self

        def __exit__(self, exc_type, exc, tb):
            return False

    class ConnectionPool:
        def __init__(self, conninfo=None, min_size=None, max_size=None, open=True, dsn=None):
            self._conninfo = conninfo or dsn

        @contextlib.contextmanager
        def connection(self):
            conn = FakeConnection(self._conninfo)
            try:
                yield conn
            finally:
                conn.close()

    psycopg = types.ModuleType("psycopg")
    psycopg_types = types.ModuleType("psycopg.types")
    psycopg_json = types.ModuleType("psycopg.types.json")
    psycopg_json.Json = JsonWrapper
    psycopg_types.json = psycopg_json
    psycopg.types = psycopg_types

    psycopg_pool = types.ModuleType("psycopg_pool")
    psycopg_pool.ConnectionPool = ConnectionPool

    sys.modules["psycopg"] = psycopg
    sys.modules["psycopg.types"] = psycopg_types
    sys.modules["psycopg.types.json"] = psycopg_json
    sys.modules["psycopg_pool"] = psycopg_pool


install_psycopg_shims()

from mem0 import Memory  # noqa: E402

_orig_httpx_send = httpx.Client.send


def _shim_httpx_send(self, request, *args, **kwargs):
    if request.url.host == "127.0.0.1" and request.url.path.endswith("/embeddings"):
        payload = {
            "object": "list",
            "data": [{"object": "embedding", "index": 0, "embedding": [0.1, 0.2]}],
            "model": "fake-embedding",
            "usage": {"prompt_tokens": 1, "total_tokens": 1},
        }
        return httpx.Response(200, json=payload, request=request)

    if request.url.host == "127.0.0.1" and request.url.path.endswith("/chat/completions"):
        payload = {
            "id": "chatcmpl-fake",
            "object": "chat.completion",
            "created": 1,
            "model": "fake-chat",
            "choices": [
                {
                    "index": 0,
                    "message": {"role": "assistant", "content": "{\"facts\":[]}"},
                    "finish_reason": "stop",
                }
            ],
            "usage": {"prompt_tokens": 1, "completion_tokens": 1, "total_tokens": 2},
        }
        return httpx.Response(200, json=payload, request=request)

    return _orig_httpx_send(self, request, *args, **kwargs)


httpx.Client.send = _shim_httpx_send


def build_config(args: argparse.Namespace) -> dict:
    base_url = args.provider_base_url.rstrip("/")
    openai_base_url = base_url if base_url.endswith("/v1") else base_url + "/v1"
    return {
        "llm": {
            "provider": "openai",
            "config": {
                "model": args.llm_model,
                "api_key": args.provider_api_key,
                "openai_base_url": openai_base_url,
            },
        },
        "embedder": {
            "provider": "openai",
            "config": {
                "model": args.embedding_model,
                "api_key": args.provider_api_key,
                "openai_base_url": openai_base_url,
                "embedding_dims": args.embedding_dims,
            },
        },
        "vector_store": {
            "provider": "pgvector",
            "config": {
                "collection_name": args.collection_name,
                "embedding_model_dims": args.embedding_dims,
                "connection_string": args.pg_connection_string,
            },
        },
        "history_db_path": args.history_db_path,
    }


def build_metadata(scenario: dict) -> dict | None:
    metadata = dict(scenario.get("metadata") or {})
    if scenario.get("app_id") is not None:
        metadata["app_id"] = scenario["app_id"]
    return metadata or None


def main() -> int:
    parser = argparse.ArgumentParser(description="Run the A-path mem0 add(infer=false) scenario.")
    parser.add_argument("--scenario", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--pg-connection-string", required=True)
    parser.add_argument("--history-db-path", required=True)
    parser.add_argument("--provider-base-url", required=True)
    parser.add_argument("--provider-api-key", default="dummy")
    parser.add_argument("--llm-model", default="fake-chat")
    parser.add_argument("--embedding-model", default="fake-embedding")
    parser.add_argument("--embedding-dims", type=int, default=2)
    parser.add_argument("--collection-name", default="memories")
    args = parser.parse_args()

    scenario = load_json(args.scenario)
    messages = scenario.get("messages")
    if not isinstance(messages, list):
        raise SystemExit("scenario.messages must be a list")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    Path(args.history_db_path).parent.mkdir(parents=True, exist_ok=True)

    config = build_config(args)
    memory = Memory.from_config(config)
    result = memory.add(
        messages=messages,
        user_id=scenario.get("user_id"),
        agent_id=scenario.get("agent_id"),
        run_id=scenario.get("run_id"),
        metadata=build_metadata(scenario),
        infer=scenario.get("infer", False),
        memory_type=scenario.get("memory_type"),
        prompt=scenario.get("prompt"),
    )

    if not isinstance(result, dict) or "results" not in result:
        raise SystemExit("mem0 add() did not return the expected results payload")

    args.output.write_text(
        json.dumps(
            {
                "scenario": scenario,
                "result": result,
            },
            indent=2,
            sort_keys=True,
        )
    )

    print(json.dumps({"status": "ok", "results": len(result.get("results", []))}, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
