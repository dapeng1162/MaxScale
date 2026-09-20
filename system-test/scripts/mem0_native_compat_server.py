#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

from mem0 import Memory


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def verify_token(expected_api_key: str, authorization: str | None) -> None:
    if authorization != f"Token {expected_api_key}":
        raise PermissionError("Invalid API token.")


def build_memory(args: argparse.Namespace) -> Memory:
    config = {
        "version": "v1.1",
        "vector_store": {
            "provider": "pgvector",
            "config": {
                "host": args.pg_host,
                "port": args.pg_port,
                "dbname": args.pg_database,
                "user": args.pg_user,
                "password": args.pg_password,
                "collection_name": args.collection_name,
                "embedding_model_dims": args.embedding_dimensions,
                "diskann": False,
                "hnsw": True,
            },
        },
        "llm": {
            "provider": "openai",
            "config": {
                "api_key": args.llm_api_key,
                "openai_base_url": args.llm_base_url,
                "model": args.llm_model,
                "temperature": 0.0,
                "top_p": 0.1,
                "top_k": 1,
            },
        },
        "embedder": {
            "provider": "openai",
            "config": {
                "api_key": args.embedding_api_key,
                "openai_base_url": args.embedding_base_url,
                "model": args.embedding_model,
                "embedding_dims": args.embedding_dimensions,
            },
        },
        "history_db_path": str(args.history_db_path),
    }

    if args.graph_provider == "apache_age":
        graph_name = args.graph_name or f"{args.collection_name}_graph"
        config["graph_store"] = {
            "provider": "apache_age",
            "config": {
                "host": args.pg_host,
                "port": args.pg_port,
                "database": args.pg_database,
                "username": args.pg_user,
                "password": args.pg_password,
                "graph_name": graph_name,
            },
        }

    return Memory.from_config(config)


def query_params(path: str) -> dict[str, str]:
    parsed = urlparse(path)
    result = {}
    for key, values in parse_qs(parsed.query).items():
        if values:
            result[key] = values[-1]
    return result


class NativeMem0Handler(BaseHTTPRequestHandler):
    memory: Memory
    api_key: str

    def do_GET(self) -> None:
        try:
            verify_token(self.api_key, self.headers.get("Authorization"))
            if urlparse(self.path).path == "/v1/ping/":
                self._send_json(
                    200,
                    {
                        "ok": True,
                        "user_email": None,
                        "org_id": "native-local-org",
                        "project_id": "native-local-project",
                    },
                )
                return
            self._send_json(404, {"detail": "Not found"})
        except PermissionError as exc:
            self._send_json(401, {"detail": str(exc)})

    def do_POST(self) -> None:
        try:
            verify_token(self.api_key, self.headers.get("Authorization"))
            payload = self._read_json()
            path = urlparse(self.path).path

            if path == "/v1/memories/":
                kwargs = {
                    key: payload.get(key)
                    for key in ["user_id", "agent_id", "run_id", "metadata", "infer", "memory_type", "prompt"]
                    if payload.get(key) is not None
                }
                result = self.memory.add(payload.get("messages"), **kwargs)
                self._send_json(200, result)
                return

            if path == "/v2/memories/search/":
                top_k = payload.get("top_k")
                limit = payload.get("limit")
                search_limit = int(top_k if top_k is not None else limit if limit is not None else 100)
                kwargs = {
                    key: payload.get(key)
                    for key in ["user_id", "agent_id", "run_id", "filters", "threshold"]
                    if payload.get(key) is not None
                }
                kwargs["limit"] = search_limit
                result = self.memory.search(payload.get("query"), **kwargs)
                self._send_json(200, result)
                return

            self._send_json(404, {"detail": "Not found"})
        except PermissionError as exc:
            self._send_json(401, {"detail": str(exc)})
        except Exception as exc:
            self._send_json(500, {"detail": str(exc)})

    def do_DELETE(self) -> None:
        try:
            verify_token(self.api_key, self.headers.get("Authorization"))
            if urlparse(self.path).path != "/v1/memories/":
                self._send_json(404, {"detail": "Not found"})
                return

            params = query_params(self.path)
            result = self.memory.delete_all(
                user_id=params.get("user_id"),
                agent_id=params.get("agent_id"),
                run_id=params.get("run_id"),
            )
            self._send_json(200, result)
        except PermissionError as exc:
            self._send_json(401, {"detail": str(exc)})
        except Exception as exc:
            self._send_json(500, {"detail": str(exc)})

    def log_message(self, format: str, *args) -> None:
        return

    def _read_json(self) -> dict:
        content_length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(content_length)
        if not raw:
            return {}
        return json.loads(raw)

    def _send_json(self, status: int, payload: dict) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Expose native mem0 with the hosted /v1 compatibility API.")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--api-key", required=True)
    parser.add_argument("--collection-name", required=True)
    parser.add_argument("--history-db-path", type=Path, required=True)
    parser.add_argument("--pg-host", default="127.0.0.1")
    parser.add_argument("--pg-port", type=int, default=5432)
    parser.add_argument("--pg-database", default="test")
    parser.add_argument("--pg-user", default="test")
    parser.add_argument("--pg-password", default="test")
    parser.add_argument("--llm-base-url", required=True)
    parser.add_argument("--llm-api-key", required=True)
    parser.add_argument("--llm-model", required=True)
    parser.add_argument("--embedding-base-url", required=True)
    parser.add_argument("--embedding-api-key", required=True)
    parser.add_argument("--embedding-model", required=True)
    parser.add_argument("--embedding-dimensions", type=int, required=True)
    parser.add_argument("--graph-provider", choices=["apache_age"], default=None)
    parser.add_argument("--graph-name", default=None)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    require(args.collection_name.replace("_", "").isalnum(), "collection name must be alphanumeric/underscore")
    args.history_db_path.parent.mkdir(parents=True, exist_ok=True)

    handler = type(
        "ConfiguredNativeMem0Handler",
        (NativeMem0Handler,),
        {
            "memory": build_memory(args),
            "api_key": args.api_key,
        },
    )
    server = ThreadingHTTPServer((args.host, args.port), handler)

    try:
        server.serve_forever()
    finally:
        server.server_close()

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
