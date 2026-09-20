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


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def write_json(path: Path, payload: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n")


def make_client(host: str, api_key: str) -> MemoryClient:
    return MemoryClient(
        api_key=api_key,
        host=host,
        client=httpx.Client(verify=False, timeout=300, trust_env=False),
    )


def first_result(response: dict) -> dict:
    require(isinstance(response, dict), "response must be an object")
    results = response.get("results")
    require(isinstance(results, list) and len(results) == 1, "response must contain exactly one result")
    require(isinstance(results[0], dict), "result item must be an object")
    return results[0]


def exercise_core_flow(client: MemoryClient, user_id: str) -> str:
    add_item = first_result(
        client.add(
            {"role": "user", "name": "sdk-actor", "content": "Remember I like pizza"},
            infer=False,
            metadata={"suite": "mem0wrap-sdk", "phase": "seed"},
            user_id=user_id,
        )
    )
    memory_id = add_item.get("id")
    require(isinstance(memory_id, str) and memory_id, "add() must return a memory id")

    get_result = client.get(memory_id)
    require(get_result.get("memory") == "Remember I like pizza", "get() must return inserted text")
    require(get_result.get("user_id") == user_id, "get() must return user scope")
    require(get_result.get("actor_id") == "sdk-actor", "get() must return actor scope")
    require(get_result.get("metadata", {}).get("suite") == "mem0wrap-sdk", "get() must return metadata")

    get_all_items = client.get_all(filters={"user_id": user_id}).get("results")
    require(isinstance(get_all_items, list) and len(get_all_items) == 1, "get_all() must return scoped row")
    require(get_all_items[0].get("id") == memory_id, "get_all() must return inserted memory")

    search_items = client.search("pizza", filters={"user_id": user_id}, top_k=5).get("results")
    require(isinstance(search_items, list) and len(search_items) == 1, "search() must return scoped hit")
    search_item = search_items[0]
    require(search_item.get("id") == memory_id, "search() must return inserted memory")
    require(search_item.get("memory") == "Remember I like pizza", "search() must return inserted text")
    require(search_item.get("user_id") == user_id, "search() must return user scope")
    require(search_item.get("metadata", {}).get("suite") == "mem0wrap-sdk", "search() must return metadata")

    update_result = client.update(
        memory_id,
        text="Remember I like coffee",
        metadata={"suite": "mem0wrap-sdk", "phase": "updated"},
    )
    require(isinstance(update_result, dict), "update() must return an object response")

    updated_get = client.get(memory_id)
    require(updated_get.get("memory") == "Remember I like coffee", "update() must change text")
    require(updated_get.get("metadata", {}).get("phase") == "updated", "update() must change metadata")

    history_before_delete = client.history(memory_id)
    require(isinstance(history_before_delete, list), "history() must return a list")
    require([item.get("event") for item in history_before_delete] == ["ADD", "UPDATE"],
            "history() must return ordered ADD/UPDATE events")

    delete_result = client.delete(memory_id)
    require(isinstance(delete_result, dict), "delete() must return an object response")

    history_after_delete = client.history(memory_id)
    require([item.get("event") for item in history_after_delete] == ["ADD", "UPDATE", "DELETE"],
            "history() after delete must include DELETE")

    client.add("Remember I like tea", infer=False, metadata={"phase": "bulk"}, user_id=user_id)
    client.add("Remember I like milk", infer=False, metadata={"phase": "bulk"}, user_id=user_id)
    delete_all_result = client.delete_all(user_id=user_id)
    require(isinstance(delete_all_result, dict), "delete_all() must return an object response")
    require(client.get_all(filters={"user_id": user_id}).get("results") == [], "delete_all() must remove scoped rows")

    client.add("Remember I like soup", infer=False, metadata={"phase": "reset"}, user_id=user_id)
    reset_result = client.reset()
    require(reset_result.get("message") == "Client reset successful. All users and memories deleted.",
            "reset() must return SDK success message")
    require(client.get_all(filters={"user_id": user_id}).get("results") == [], "reset() must remove visible rows")

    return memory_id


def exercise_tenant_isolation(client_a: MemoryClient, client_b: MemoryClient, suffix: str) -> dict:
    user_a = f"tenant-a-{suffix}"
    user_b = f"tenant-b-{suffix}"
    item_a = first_result(client_a.add("Remember tenant A likes apples", infer=False, user_id=user_a))
    item_b = first_result(client_b.add("Remember tenant B likes bananas", infer=False, user_id=user_b))

    visible_a = client_a.get_all(filters={"user_id": user_a}).get("results")
    hidden_b_from_a = client_a.get_all(filters={"user_id": user_b}).get("results")
    visible_b = client_b.get_all(filters={"user_id": user_b}).get("results")
    hidden_a_from_b = client_b.get_all(filters={"user_id": user_a}).get("results")

    require(isinstance(visible_a, list) and [row.get("id") for row in visible_a] == [item_a["id"]],
            "tenant A must see only its memory")
    require(hidden_b_from_a == [], "tenant A must not see tenant B rows")
    require(isinstance(visible_b, list) and [row.get("id") for row in visible_b] == [item_b["id"]],
            "tenant B must see only its memory")
    require(hidden_a_from_b == [], "tenant B must not see tenant A rows")

    return {
        "tenant_a_memory_id": item_a["id"],
        "tenant_b_memory_id": item_b["id"],
        "tenant_a_user": user_a,
        "tenant_b_user": user_b,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True)
    parser.add_argument("--api-key-a", required=True)
    parser.add_argument("--api-key-b", required=True)
    parser.add_argument("--wrong-api-key", required=True)
    parser.add_argument("--user-id", required=True)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    try:
        make_client(args.host, args.wrong_api_key)
    except ValueError as exc:
        require("Invalid API key" in str(exc), "invalid api key should fail during client init")
    else:
        raise RuntimeError("invalid api key should not initialize MemoryClient")

    client_a = make_client(args.host, args.api_key_a)
    client_b = make_client(args.host, args.api_key_b)

    memory_id = exercise_core_flow(client_a, args.user_id)
    tenant_summary = exercise_tenant_isolation(client_a, client_b, args.user_id)

    write_json(
        Path(args.output),
        {
            "methods": [
                "init",
                "add",
                "get",
                "get_all",
                "search",
                "update",
                "history",
                "delete",
                "delete_all",
                "reset",
            ],
            "memory_id": memory_id,
            "status": "ok",
            **tenant_summary,
        },
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
