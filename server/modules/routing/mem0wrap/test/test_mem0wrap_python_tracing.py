#!/usr/bin/env python3

from __future__ import annotations

from contextlib import contextmanager
from pathlib import Path
import sys


SCRIPT_DIR = Path(__file__).resolve().parents[1] / "script"
sys.path.insert(0, str(SCRIPT_DIR))

import maxscale_mem0wrap_stores as stores  # noqa: E402
import maxscale_mem0wrap_routes as routes  # noqa: E402
from maxscale_mem0wrap_backend_context import (  # noqa: E402
    EndpointContext,
    ProviderContext,
    RequestContext,
    TenantContext,
    current_context,
    current_cursor,
)


class FakeCursor:
    def __init__(self) -> None:
        self.queries = []
        self.fetchall_rows = []

    def execute(self, query, params=None) -> None:
        self.queries.append((query, params))

    def fetchall(self):
        return self.fetchall_rows

    def fetchone(self):
        query = self.queries[-1][0]
        if "current_schema()" in query:
            return ["mem0_test"]
        if "to_regclass" in query or "to_regtype" in query:
            return [True]
        return [None]


def main() -> int:
    captured = []

    @contextmanager
    def fake_start_span(name, *, attributes=None, context=None, kind=None):
        captured.append((name, attributes or {}))
        yield object()

    stores.start_span = fake_start_span

    context = RequestContext(
        generation=7,
        endpoint=EndpointContext("pg1", "127.0.0.1", 5432, "mem0_shard1", "u", "p"),
        tenant=TenantContext("shard1", "user_tenant0000000001", "mem0_tenant_tenant0000000001"),
        providers=ProviderContext("", "", "chat-model", "", "", "embed-model", 2, True),
    )

    cursor = FakeCursor()
    ctx_token = current_context.set(context)
    cursor_token = current_cursor.set(cursor)
    try:
        stores.MaxScalePostgresVectorStore().list(limit=1)
        stores.MaxScalePostgresHistoryStore().reset()
        graph_store = stores.MaxScalePostgresGraphStore(None)
        graph_store.reset()
        graph_store.add_from_results(
            {"results": [{"id": "memory-1", "memory": "Alice likes hiking with Bob."}]},
            {"user_id": "locomo_user"},
        )
        cursor.fetchall_rows = [
            ("memory-1", "locomo_user", "mentions", "Alice"),
            ("memory-1", "locomo_user", "has_memory", "Alice likes hiking with Bob."),
        ]
        relations = graph_store.search(
            "Where does Alice hike?",
            {"user_id": "locomo_user"},
            [{"id": "memory-1"}],
            limit=10,
        )
    finally:
        current_cursor.reset(cursor_token)
        current_context.reset(ctx_token)

    assert relations[0]["source"] == "locomo_user", relations
    assert relations[0]["target"] == "Alice", relations
    assert any("mem0_graph_relations" in query for query, _ in cursor.queries), cursor.queries

    runtime = routes.MaxScaleMem0Runtime.__new__(routes.MaxScaleMem0Runtime)
    config = runtime._memory_config(context)
    assert "current date" in config["custom_instructions"], config
    assert '"facts"' not in config["custom_instructions"], config
    assert "current date" in config["custom_fact_extraction_prompt"], config
    assert "Session timestamp" in config["custom_fact_extraction_prompt"], config

    request_body = {
        "messages": [{"role": "user", "content": "I met Sarah yesterday."}],
        "metadata": {"timestamp": "1:56 pm on 8 May, 2023"},
        "user_id": "locomo_user",
        "ignored": "not forwarded",
    }
    add_args = runtime._add_args(request_body)
    assert "ignored" not in add_args, add_args
    assert add_args["messages"][0]["content"].startswith("[Session timestamp: 1:56 pm on 8 May, 2023]\n"), add_args
    assert request_body["messages"][0]["content"] == "I met Sarah yesterday.", request_body

    raw_body = {
        "messages": [{"role": "user", "content": "I met Sarah yesterday."}],
        "metadata": {"timestamp": "1:56 pm on 8 May, 2023"},
        "infer": False,
    }
    raw_args = runtime._add_args(raw_body)
    assert raw_args["messages"][0]["content"] == "I met Sarah yesterday.", raw_args

    prefixed_body = {
        "messages": {"role": "user", "content": "[Session timestamp: old]\nAlready tagged."},
        "metadata": {"timestamp": "new"},
    }
    prefixed_args = runtime._add_args(prefixed_body)
    assert prefixed_args["messages"]["content"] == prefixed_body["messages"]["content"], prefixed_args

    roles = {attrs.get("mem0.store.role") for _, attrs in captured}
    assert {"vector", "history", "graph"} <= roles, captured
    assert any(name == "mem0.db.vector.list" for name, _ in captured), captured
    assert any(name == "mem0.db.history.reset" for name, _ in captured), captured
    assert any(name == "mem0.db.graph.reset" for name, _ in captured), captured
    assert all(attrs.get("db.namespace") == "mem0_shard1" for _, attrs in captured), captured
    print("ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
