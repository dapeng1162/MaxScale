#!/usr/bin/env python3

from __future__ import annotations

import argparse
import traceback
import hashlib
import json
import math
import os
import re
import signal
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor, as_completed
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


DEFAULT_OUTPUT_ROOT = Path("/workspaces/maxscale/.build/mem0_locomo")
DEFAULT_EVAL_ROOT = Path("/workspaces/mem0/evaluation")
DEFAULT_DATASET = Path("/tmp/locomo/data/locomo10.json")
DEFAULT_RUN_ID = "locomo-smoke"
DEFAULT_MAXSCALE_PREFIX = Path("/workspaces/run2")
DEFAULT_MEM0WRAP_CLIENT_API_KEY = (
    "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-locomo0000000001"
)
GRAPH_NAME = "mem0_graph"
OFFICIAL_SCORER = Path("/workspaces/maxscale/system-test/scripts/mem0_locomo_official_score.py")
DEFAULT_PROVIDER_MAX_RETRIES = 8
DEFAULT_PROVIDER_BASE_DELAY_SECONDS = 5.0
DEFAULT_PROVIDER_MAX_DELAY_SECONDS = 120.0
DEEPSEEK_DISABLED_THINKING = {"thinking": {"type": "disabled"}}


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def run_command(cmd: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(cmd))
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def read_json(path: Path) -> dict | list:
    return json.loads(path.read_text())


def write_json(path: Path, payload: dict | list) -> None:
    path.write_text(json.dumps(payload, indent=2) + "\n")


def read_kv_file(path: Path) -> dict[str, str]:
    values = {}
    for raw in path.read_text().splitlines():
        line = raw.strip()
        if not line or ":" not in line:
            continue
        key, value = line.split(":", 1)
        values[key.strip()] = value.strip()
    return values


def normalize_provider_url(value: str) -> str:
    value = value.strip()
    if value and "://" not in value:
        value = "https://" + value
    return value.rstrip("/")


def apply_provider_file(path: Path | None, base_url: str | None, api_key: str | None) -> tuple[str | None, str | None]:
    if path is None:
        return base_url, api_key

    require(path.exists(), f"Provider file not found: {path}")
    values = read_kv_file(path)
    return (
        normalize_provider_url(values.get("base_url", "") or base_url or ""),
        values.get("key", "") or api_key or "",
    )


def json_object(raw: str) -> dict:
    if not raw.strip():
        return {}
    value = json.loads(raw)
    require(isinstance(value, dict), "JSON extra body must be an object")
    return value


def deepseek_v4_requires_thinking(base_url: str | None, model: str | None) -> bool:
    return bool(
        base_url
        and model
        and "api.deepseek.com" in base_url.lower()
        and model.lower().startswith("deepseek-v4-")
    )


def with_deepseek_disabled_thinking(base_url: str | None, model: str | None, raw_extra_body: str) -> str:
    extra_body = json_object(raw_extra_body)
    if deepseek_v4_requires_thinking(base_url, model):
        extra_body.update(DEEPSEEK_DISABLED_THINKING)
    return json.dumps(extra_body, separators=(",", ":")) if extra_body else ""


def scrub_proxy_env(env: dict[str, str] | None = None) -> dict[str, str]:
    cleaned = dict(os.environ if env is None else env)
    for key in ["http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"]:
        cleaned.pop(key, None)
    cleaned["NO_PROXY"] = "127.0.0.1,localhost,::1"
    cleaned["no_proxy"] = "127.0.0.1,localhost,::1"
    return cleaned


def pick_port(port: int) -> int:
    if port != 0:
        return port

    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def hash_embed_text(text: str, dimensions: int) -> list[float]:
    vector = [0.0] * dimensions
    tokens = re.findall(r"[a-z0-9]+", text.lower())
    if not tokens:
        return vector

    features = list(tokens)
    features.extend(f"{a}_{b}" for a, b in zip(tokens, tokens[1:]))

    for feature in features:
        digest = hashlib.sha256(feature.encode("utf-8")).digest()
        index = int.from_bytes(digest[:4], "big") % dimensions
        sign = 1.0 if digest[4] & 1 else -1.0
        weight = 0.7 if "_" in feature else 1.0
        vector[index] += sign * weight

    norm = math.sqrt(sum(value * value for value in vector))
    if norm == 0:
        return vector

    return [value / norm for value in vector]


class EmbeddingHandler(BaseHTTPRequestHandler):
    dimensions = 64

    def do_GET(self) -> None:
        if self.path in {"/healthz", "/v1/healthz"}:
            self._send_json(200, {"ok": True, "dimensions": self.dimensions})
        else:
            self._send_json(404, {"error": {"message": "Not found"}})

    def do_POST(self) -> None:
        if not self.path.endswith("/embeddings"):
            self._send_json(404, {"error": {"message": "Not found"}})
            return

        try:
            body = self.rfile.read(int(self.headers.get("Content-Length", "0")))
            payload = json.loads(body or b"{}")
        except json.JSONDecodeError as exc:
            self._send_json(400, {"error": {"message": f"Invalid JSON: {exc}"}})
            return

        inputs = payload.get("input", "")
        if isinstance(inputs, str):
            texts = [inputs]
        elif isinstance(inputs, list) and all(isinstance(item, str) for item in inputs):
            texts = inputs
        else:
            self._send_json(400, {"error": {"message": "input must be a string or list of strings"}})
            return

        data = [
            {
                "object": "embedding",
                "index": index,
                "embedding": hash_embed_text(text, self.dimensions),
            }
            for index, text in enumerate(texts)
        ]
        response = {
            "object": "list",
            "model": payload.get("model", "hash-embedding"),
            "data": data,
            "usage": {
                "prompt_tokens": sum(len(text.split()) for text in texts),
                "total_tokens": sum(len(text.split()) for text in texts),
            },
        }
        self._send_json(200, response)

    def log_message(self, format: str, *args) -> None:
        return

    def _send_json(self, status: int, payload: dict) -> None:
        encoded = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        self.wfile.write(encoded)


class EmbeddingServer:
    def __init__(self, host: str, port: int, dimensions: int):
        handler = type("ConfiguredEmbeddingHandler", (EmbeddingHandler,), {"dimensions": dimensions})
        self.server = ThreadingHTTPServer((host, port), handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    def start(self) -> None:
        self.thread.start()

    def stop(self) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)


def wait_for_url(
    url: str,
    headers: dict[str, str] | None = None,
    timeout: float = 30.0,
    cafile: Path | None = None,
) -> None:
    deadline = time.time() + timeout
    last_error = "unknown error"
    handlers: list[urllib.request.BaseHandler] = [urllib.request.ProxyHandler({})]
    if cafile is not None:
        handlers.append(urllib.request.HTTPSHandler(context=ssl.create_default_context(cafile=str(cafile))))
    opener = urllib.request.build_opener(*handlers)

    while time.time() < deadline:
        try:
            request = urllib.request.Request(url, headers=headers or {})
            with opener.open(request, timeout=5) as response:
                if 200 <= response.status < 300:
                    return
                last_error = f"HTTP {response.status}"
        except urllib.error.HTTPError as exc:
            last_error = f"HTTP {exc.code}: {exc.read().decode('utf-8', errors='replace')}"
        except OSError as exc:
            last_error = str(exc)

        time.sleep(0.2)

    raise RuntimeError(f"Timed out waiting for {url}: {last_error}")


def sql_quote(value: str) -> str:
    return "'" + value.replace("'", "''") + "'"


def sql_ident(value: str) -> str:
    require(re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]{0,62}", value) is not None, f"Invalid SQL identifier: {value}")
    return '"' + value.replace('"', '""') + '"'


def is_mem0wrap_api_key(value: str) -> bool:
    return re.fullmatch(r"hmac-sha256:[0-9a-f]{64}-[A-Za-z0-9]{16}", value or "") is not None


def tenant_id_from_api_key(value: str) -> str:
    require(is_mem0wrap_api_key(value), "mem0wrap requires a hmac-sha256:<64 hex>-<16 tenant id> client API key")
    return value.rsplit("-", 1)[1]


def tenant_schema_from_api_key(value: str) -> str:
    return "user_" + tenant_id_from_api_key(value)


def tenant_role_from_api_key(value: str) -> str:
    return "mem0_tenant_" + tenant_id_from_api_key(value)


def pg_settings(args: argparse.Namespace, pg_database: str | None = None) -> dict[str, str]:
    return {
        "host": os.getenv("PG_BACKEND_HOST", "127.0.0.1"),
        "master_port": os.getenv("PG_MASTER_PORT", "5432"),
        "replica_port": os.getenv("PG_REPLICA_PORT", "5433"),
        "user": os.getenv("PG_BACKEND_USER", "test"),
        "password": os.getenv("PG_BACKEND_PASSWORD", "test"),
        "database": pg_database or args.pg_database,
    }


def pg_conninfo(settings: dict[str, str]) -> str:
    return (
        f"postgresql://{settings['user']}:{settings['password']}"
        f"@{settings['host']}:{settings['master_port']}/{settings['database']}"
    )


def shard_pg_database(args: argparse.Namespace, shard_index: int | None) -> str:
    if shard_index is None or args.shard_size <= 0:
        return args.pg_database

    prefix = args.pg_database_prefix or re.sub(r"[^A-Za-z0-9_]", "_", args.run_id)
    if not re.match(r"[A-Za-z_]", prefix):
        prefix = "mem0_" + prefix
    prefix = re.sub(r"_+", "_", prefix).strip("_") or "mem0_locomo"
    suffix = f"_{shard_index:02d}"
    return (prefix[: 63 - len(suffix)] + suffix).lower()


def ensure_database(args: argparse.Namespace, settings: dict[str, str]) -> None:
    database = settings["database"]
    query = f"SELECT 1 FROM pg_database WHERE datname = {sql_quote(database)}"
    result = subprocess.run(
        [
            "psql",
            "-p",
            settings["master_port"],
            "-d",
            "postgres",
            "-Atc",
            query,
        ],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    )
    if result.stdout.strip() != "1":
        run_command(
            [
                "psql",
                "-p",
                settings["master_port"],
                "-d",
                "postgres",
                "-c",
                f"CREATE DATABASE {sql_ident(database)} OWNER {sql_ident(settings['user'])};",
            ]
        )

    extension_sql = (
        "CREATE SCHEMA IF NOT EXISTS extensions; "
        "CREATE EXTENSION IF NOT EXISTS vector WITH SCHEMA extensions; "
        "DO $$ BEGIN "
        "IF EXISTS (SELECT 1 FROM pg_extension WHERE extname = 'vector' "
        "AND extnamespace <> 'extensions'::regnamespace) THEN "
        "ALTER EXTENSION vector SET SCHEMA extensions; "
        "END IF; END $$; "
        "CREATE EXTENSION IF NOT EXISTS age; "
        "GRANT USAGE ON SCHEMA extensions TO PUBLIC; "
        "GRANT USAGE ON SCHEMA ag_catalog TO PUBLIC; "
        "GRANT SELECT ON ALL TABLES IN SCHEMA ag_catalog TO PUBLIC;"
    )

    run_command(["psql", "-p", settings["master_port"], "-d", database, "-c", extension_sql])


def shard_port(base_port: int, shard_index: int | None, parallel_shards: int) -> int:
    if base_port == 0:
        return pick_port(0)
    if shard_index is not None and parallel_shards > 1:
        return base_port + shard_index
    return base_port


def render_mem0wrap_maxscale_config(
    output_root: Path,
    maxscale_prefix: Path,
    http_port: int,
    admin_port: int,
    maxscale_threads: int,
    pg_database: str,
    pg_master_port: str,
    pg_replica_port: str,
    llm_base_url: str,
    llm_api_key: str,
    llm_model: str,
    embedding_base_url: str,
    embedding_api_key: str,
    embedding_model: str,
    embedding_dimensions: int,
    client_api_key: str,
    graph_enabled: bool,
    tls_cert: Path,
    tls_key: Path,
    worker_python: Path,
) -> str:
    return f"""[maxscale]
cachedir={output_root / "cache"}
datadir={output_root / "cache"}
language={maxscale_prefix / "share/maxscale"}
libdir={maxscale_prefix / "lib"}
load_persisted_configs=false
logdir={output_root / "log"}
module_configdir={output_root / "module"}
persist_runtime_changes=false
persistdir={output_root / "cache/maxscale.cnf.d"}
piddir={output_root / "run"}
threads={maxscale_threads}
admin_port={admin_port}
admin_auth=true

[Mem0wrap-Monitor]
type=monitor
module=pgmon
servers=server1,server2
user=test
password=test
monitor_interval=500ms

[Mem0wrap-Shard1]
type=include
servers=server1,server2
database={pg_database}
key_hashes={client_api_key}

[Mem0wrap-Service]
type=service
router=mem0wrap
topology=Mem0wrap-Shard1
user=mem0wrap_locomo
password=mem0wrap_locomo
backend_user=test
backend_password=test
worker_python={worker_python}
worker_script={maxscale_prefix / "bin/maxscale-mem0wrap-worker"}
mem0_source_dir={maxscale_prefix / "share/maxscale/mem0wrap/mem0-2.0.1"}
llm_base_url={llm_base_url}
llm_api_key={llm_api_key}
llm_model={llm_model}
embedding_base_url={embedding_base_url}
embedding_api_key={embedding_api_key}
embedding_model={embedding_model}
embedding_dimensions={embedding_dimensions}
backend_pool_max_backends_per_endpoint=50
backend_pool_max_backends=200
backend_pool_idle_timeout=300s
enable_graph={str(graph_enabled).lower()}

[Mem0wrap-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port={http_port}
ssl=true
ssl_key={tls_key}
ssl_cert={tls_cert}
ssl_version=TLSv1.2,TLSv1.3
mem0protocol.max_body_size=16Mi
mem0protocol.max_header_size=64Ki
mem0protocol.api_key_hash_max_length=512

[server1]
type=server
address=127.0.0.1
port={pg_master_port}
protocol=postgres

[server2]
type=server
address=127.0.0.1
port={pg_replica_port}
protocol=postgres
"""


def render_maxscale_config(
    output_root: Path,
    maxscale_prefix: Path,
    router: str,
    http_port: int,
    admin_port: int,
    maxscale_threads: int,
    pg_database: str,
    pg_master_port: str,
    pg_replica_port: str,
    llm_base_url: str,
    llm_api_key: str,
    llm_model: str,
    llm_extra_body: str,
    embedding_base_url: str,
    embedding_api_key: str,
    embedding_model: str,
    embedding_dimensions: int,
    client_api_key: str,
    provider_timeout: str,
    graph_enabled: bool,
    tls_cert: Path | None,
    tls_key: Path | None,
    worker_python: Path,
) -> str:
    cache_dir = output_root / "cache"
    log_dir = output_root / "log"
    module_dir = output_root / "module"
    pid_dir = output_root / "run"
    persist_dir = cache_dir / "maxscale.cnf.d"

    for path in [cache_dir, log_dir, module_dir, pid_dir, persist_dir]:
        path.mkdir(parents=True, exist_ok=True)

    require(router == "mem0wrap", "Only the mem0wrap MaxScale route is supported")
    require(tls_cert is not None and tls_key is not None, "mem0wrap requires TLS certificate paths")
    return render_mem0wrap_maxscale_config(
        output_root,
        maxscale_prefix,
        http_port,
        admin_port,
        maxscale_threads,
        pg_database,
        pg_master_port,
        pg_replica_port,
        llm_base_url,
        llm_api_key,
        llm_model,
        embedding_base_url,
        embedding_api_key,
        embedding_model,
        embedding_dimensions,
        client_api_key,
        graph_enabled,
        tls_cert,
        tls_key,
        worker_python,
    )


def bootstrap_schema(args: argparse.Namespace, settings: dict[str, str]) -> None:
    bootstrap_mem0wrap_schema(args.embedding_dimensions, settings, args.client_api_key)


def bootstrap_mem0wrap_schema(embedding_dimensions: int, settings: dict[str, str], client_api_key: str) -> None:
    schema = tenant_schema_from_api_key(client_api_key)
    role = tenant_role_from_api_key(client_api_key)
    backend_user = settings["user"]
    sql = (
        "BEGIN;\n"
        f"DO $$ BEGIN CREATE ROLE {sql_ident(role)} NOLOGIN; "
        "EXCEPTION WHEN duplicate_object THEN NULL; END $$;\n"
        "CREATE SCHEMA IF NOT EXISTS extensions;\n"
        "CREATE EXTENSION IF NOT EXISTS vector WITH SCHEMA extensions;\n"
        "DO $$ BEGIN "
        "IF EXISTS (SELECT 1 FROM pg_extension WHERE extname = 'vector' "
        "AND extnamespace <> 'extensions'::regnamespace) THEN "
        "ALTER EXTENSION vector SET SCHEMA extensions; "
        "END IF; END $$;\n"
        f"CREATE SCHEMA IF NOT EXISTS {sql_ident(schema)} AUTHORIZATION {sql_ident(role)};\n"
        f"ALTER SCHEMA {sql_ident(schema)} OWNER TO {sql_ident(role)};\n"
        f"CREATE TABLE IF NOT EXISTS {sql_ident(schema)}.memories ("
        f"id UUID PRIMARY KEY, vector extensions.vector({embedding_dimensions}), payload JSONB NOT NULL);\n"
        f"CREATE TABLE IF NOT EXISTS {sql_ident(schema)}.memory_history ("
        "id UUID PRIMARY KEY, memory_id TEXT NOT NULL, old_memory TEXT, new_memory TEXT, event TEXT NOT NULL, "
        "created_at TIMESTAMPTZ, updated_at TIMESTAMPTZ, is_deleted BOOLEAN DEFAULT false, "
        "actor_id TEXT, role TEXT);\n"
        f"CREATE TABLE IF NOT EXISTS {sql_ident(schema)}.memory_messages ("
        "id UUID PRIMARY KEY, session_scope TEXT, role TEXT, content TEXT, name TEXT, created_at TIMESTAMPTZ);\n"
        f"CREATE INDEX IF NOT EXISTS memory_history_memory_id_idx ON "
        f"{sql_ident(schema)}.memory_history(memory_id, created_at, updated_at);\n"
        f"CREATE INDEX IF NOT EXISTS memory_messages_scope_created_at_idx ON "
        f"{sql_ident(schema)}.memory_messages(session_scope, created_at DESC);\n"
        f"ALTER TABLE {sql_ident(schema)}.memories OWNER TO {sql_ident(role)};\n"
        f"ALTER TABLE {sql_ident(schema)}.memory_history OWNER TO {sql_ident(role)};\n"
        f"ALTER TABLE {sql_ident(schema)}.memory_messages OWNER TO {sql_ident(role)};\n"
        f"GRANT USAGE ON SCHEMA extensions TO {sql_ident(role)};\n"
        f"GRANT USAGE, CREATE ON SCHEMA {sql_ident(schema)} TO {sql_ident(role)};\n"
        f"GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA {sql_ident(schema)} TO {sql_ident(role)};\n"
        f"GRANT {sql_ident(role)} TO {sql_ident(backend_user)};\n"
        "COMMIT;\n"
    )
    run_command(
        ["psql", "-p", settings["master_port"], "-d", settings["database"], "-X", "-v", "ON_ERROR_STOP=1", "-c", sql]
    )


def reset_schema(args: argparse.Namespace, settings: dict[str, str]) -> None:
    conninfo = pg_conninfo(settings)
    run_command(
        [
            "psql",
            conninfo,
            "-c",
            f"DROP SCHEMA IF EXISTS {sql_ident(tenant_schema_from_api_key(args.client_api_key))} CASCADE;",
        ]
    )


def generate_tls_certificate(output_root: Path) -> tuple[Path, Path]:
    tls_dir = output_root / "tls"
    tls_dir.mkdir(parents=True, exist_ok=True)
    cert_path = tls_dir / "mem0wrap.crt"
    key_path = tls_dir / "mem0wrap.key"
    if cert_path.exists() and key_path.exists():
        return cert_path, key_path

    run_command(
        [
            "openssl",
            "req",
            "-x509",
            "-newkey",
            "rsa:2048",
            "-sha256",
            "-days",
            "7",
            "-nodes",
            "-subj",
            "/CN=localhost",
            "-addext",
            "subjectAltName=DNS:localhost,IP:127.0.0.1",
            "-keyout",
            str(key_path),
            "-out",
            str(cert_path),
        ]
    )
    return cert_path, key_path


def default_ca_bundle() -> Path | None:
    try:
        import certifi

        return Path(certifi.where())
    except ImportError:
        cafile = ssl.get_default_verify_paths().cafile
        return Path(cafile) if cafile else None


def write_tls_ca_bundle(output_root: Path, tls_cert: Path) -> Path:
    bundle_path = output_root / "tls" / "ca-bundle.pem"
    source_bundle = default_ca_bundle()
    content = source_bundle.read_bytes() if source_bundle and source_bundle.exists() else b""
    if content and not content.endswith(b"\n"):
        content += b"\n"
    content += tls_cert.read_bytes()
    if not content.endswith(b"\n"):
        content += b"\n"
    bundle_path.write_bytes(content)
    return bundle_path


def build_maxscale_env(args: argparse.Namespace) -> dict[str, str]:
    env = scrub_proxy_env()
    if deepseek_v4_requires_thinking(args.llm_base_url, args.llm_model):
        env["DEEPSEEK_THINKING"] = "disabled"
        env["MEM0WRAP_DEEPSEEK_THINKING"] = "disabled"
    return env


def start_maxscale(config_path: Path, maxscale_prefix: Path, env: dict[str, str]) -> subprocess.Popen[bytes]:
    return subprocess.Popen(
        [str(maxscale_prefix / "bin/maxscale"), f"--config={config_path}"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
    )


def stop_maxscale(output_root: Path) -> None:
    pid_path = output_root / "run" / "maxscale.pid"
    if not pid_path.exists():
        return

    try:
        pid = int(pid_path.read_text().strip())
    except ValueError:
        return

    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.kill(pid, sig)
        except ProcessLookupError:
            return
        time.sleep(0.5)


def collect_summary(metrics_path: Path) -> dict[str, float]:
    data = json.loads(metrics_path.read_text())
    counters = defaultdict(list)
    for items in data.values():
        for item in items:
            counters["bleu"].append(item["bleu_score"])
            counters["f1"].append(item["f1_score"])
            counters["llm"].append(item["llm_score"])

    return {
        key: (sum(values) / len(values) if values else 0.0)
        for key, values in counters.items()
    }


def collect_official_summary(scores_path: Path) -> dict[str, object]:
    data = read_json(scores_path)
    return {
        "scoring_mode": data["scoring_mode"],
        "stemming": data["stemming"],
        "total_questions": data["total_questions"],
        "overall_score": data["overall_score"],
        "category_scores": data["category_scores"],
    }


def extend_optional_arg(cmd: list[str], flag: str, value: int | None) -> None:
    if value is not None:
        cmd.extend([flag, str(value)])


def parse_evidence_session(evidence_id: str) -> int | None:
    match = re.match(r"D(\d+):", evidence_id)
    if match:
        return int(match.group(1))
    return None


def unique_speaker_name(name: str, global_index: int) -> str:
    return f"{name}__locomo{global_index:06d}"


def apply_unique_speakers(item: dict, global_index: int) -> dict:
    conversation = item["conversation"]
    original_a = conversation["speaker_a"]
    original_b = conversation["speaker_b"]
    unique_a = unique_speaker_name(original_a, global_index)
    unique_b = unique_speaker_name(original_b, global_index)

    updated_conversation = {}
    for key, value in conversation.items():
        if key == "speaker_a":
            updated_conversation[key] = unique_a
        elif key == "speaker_b":
            updated_conversation[key] = unique_b
        elif re.fullmatch(r"session_\d+", key):
            updated_chats = []
            for chat in value:
                updated_chat = dict(chat)
                if updated_chat.get("speaker") == original_a:
                    updated_chat["speaker"] = unique_a
                elif updated_chat.get("speaker") == original_b:
                    updated_chat["speaker"] = unique_b
                updated_chats.append(updated_chat)
            updated_conversation[key] = updated_chats
        else:
            updated_conversation[key] = value

    updated_item = dict(item)
    updated_item["conversation"] = updated_conversation
    return updated_item


def build_eval_dataset(
    source_path: Path,
    target_path: Path,
    conversation_offset: int,
    conversation_limit: int | None,
    session_limit: int | None,
    question_limit: int | None,
    turn_limit: int | None,
    unique_speakers: bool,
) -> Path:
    if (
        not unique_speakers
        and conversation_offset == 0
        and all(limit is None for limit in [conversation_limit, session_limit, question_limit, turn_limit])
    ):
        target_path.write_text(source_path.read_text())
        return target_path

    data = read_json(source_path)
    if conversation_offset:
        data = data[conversation_offset:]
    if conversation_limit is not None:
        data = data[:conversation_limit]

    subset = []
    for local_index, item in enumerate(data):
        global_index = conversation_offset + local_index
        conversation = item["conversation"]
        session_numbers = sorted(
            int(match.group(1))
            for key in conversation
            if (match := re.fullmatch(r"session_(\d+)", key))
        )
        if session_limit is not None:
            session_numbers = session_numbers[:session_limit]

        trimmed_conversation = {
            "speaker_a": conversation["speaker_a"],
            "speaker_b": conversation["speaker_b"],
        }
        for session_number in session_numbers:
            session_key = f"session_{session_number}"
            date_key = f"{session_key}_date_time"
            trimmed_conversation[date_key] = conversation[date_key]
            chats = conversation[session_key]
            if turn_limit is not None:
                chats = chats[:turn_limit]
            trimmed_conversation[session_key] = chats

        trimmed_questions = []
        allowed_sessions = set(session_numbers)
        for qa in item["qa"]:
            evidence = qa.get("evidence") or []
            if not evidence:
                continue

            evidence_sessions = {parse_evidence_session(entry) for entry in evidence}
            if None in evidence_sessions:
                continue

            if evidence_sessions.issubset(allowed_sessions):
                trimmed_questions.append(qa)

            if question_limit is not None and len(trimmed_questions) >= question_limit:
                break

        require(
            trimmed_questions,
            f"No QA items remained after trimming sessions={session_limit} for dataset item.",
        )
        trimmed_item = {"conversation": trimmed_conversation, "qa": trimmed_questions}
        if "sample_id" in item:
            trimmed_item["sample_id"] = item["sample_id"]
        if unique_speakers:
            trimmed_item = apply_unique_speakers(trimmed_item, global_index)
        subset.append(trimmed_item)

    target_path.write_text(json.dumps(subset, indent=2) + "\n")
    return target_path


def build_child_env(args: argparse.Namespace, http_port: int, tls_cafile: Path | None = None) -> dict[str, str]:
    answer_extra_body = with_deepseek_disabled_thinking(args.llm_base_url, args.llm_model, args.answer_extra_body)
    judge_extra_body = with_deepseek_disabled_thinking(
        args.judge_base_url or args.llm_base_url,
        args.judge_model or args.llm_model,
        args.judge_extra_body,
    )
    child_env = scrub_proxy_env()
    child_env.update(
        {
            "MEM0_HOST": f"https://127.0.0.1:{http_port}",
            "MEM0_API_KEY": args.client_api_key,
            "MEM0_SKIP_PROJECT_UPDATE": "true",
            "MEM0_TELEMETRY": "false",
            "MEM0_SERIAL_ADD": "true",
            "OPENAI_BASE_URL": args.llm_base_url,
            "OPENAI_API_KEY": args.llm_api_key,
            "MODEL": args.llm_model,
            "OPENAI_EXTRA_BODY": answer_extra_body,
            "JUDGE_BASE_URL": args.judge_base_url or args.llm_base_url,
            "JUDGE_API_KEY": args.judge_api_key or args.llm_api_key,
            "JUDGE_MODEL": args.judge_model or args.llm_model,
            "JUDGE_EXTRA_BODY": judge_extra_body,
        }
    )
    if tls_cafile is not None:
        child_env["SSL_CERT_FILE"] = str(tls_cafile)
        child_env["REQUESTS_CA_BUNDLE"] = str(tls_cafile)
    child_env.setdefault("MEM0_RATE_LIMIT_MAX_RETRIES", str(args.provider_max_retries))
    child_env.setdefault("MEM0_RATE_LIMIT_BASE_DELAY", str(args.provider_base_delay_seconds))
    child_env.setdefault("MEM0_RATE_LIMIT_MAX_DELAY", str(args.provider_max_delay_seconds))
    return child_env


def graph_suffix(args: argparse.Namespace) -> str:
    return f"graph_{args.is_graph}"


def run_single_job(
    args: argparse.Namespace,
    run_root: Path,
    eval_dataset_path: Path,
    use_external_embedding: bool,
    embedding_base_url: str | None,
    embedding_api_key: str | None,
    embedding_model: str | None,
    *,
    reset_schema_first: bool,
    conversation_offset: int,
    conversation_count: int,
    shard_index: int | None = None,
) -> dict[str, object]:
    results_dir = run_root / "results"
    results_dir.mkdir(parents=True, exist_ok=True)

    pg_database = shard_pg_database(args, shard_index)
    settings = pg_settings(args, pg_database)
    ensure_database(args, settings)

    http_port = shard_port(args.http_port, shard_index, args.parallel_shards)
    admin_port = shard_port(args.admin_port, shard_index, args.parallel_shards)
    embedding_server = None
    resolved_embedding_base_url = embedding_base_url
    resolved_embedding_api_key = embedding_api_key
    resolved_embedding_model = embedding_model

    if use_external_embedding:
        print(f"Using external embedding provider: {resolved_embedding_base_url} model={resolved_embedding_model}")
    else:
        embedding_port = shard_port(args.embedding_port, shard_index, args.parallel_shards)
        resolved_embedding_base_url = f"http://127.0.0.1:{embedding_port}/v1"
        resolved_embedding_api_key = "dummy"
        resolved_embedding_model = "hash-embedding"
        embedding_server = EmbeddingServer("127.0.0.1", embedding_port, args.embedding_dimensions)
        embedding_server.start()
        wait_for_url(f"http://127.0.0.1:{embedding_port}/healthz")

    if reset_schema_first:
        reset_schema(args, settings)
    bootstrap_schema(args, settings)

    tls_cert, tls_key = generate_tls_certificate(run_root)
    tls_cafile = write_tls_ca_bundle(run_root, tls_cert)

    config_path = run_root / "maxscale.cnf"
    config_path.write_text(
        render_maxscale_config(
            run_root,
            args.maxscale_prefix,
            args.maxscale_router,
            http_port,
            admin_port,
            args.maxscale_threads,
            pg_database,
            settings["master_port"],
            settings["replica_port"],
            args.llm_base_url,
            args.llm_api_key,
            args.llm_model,
            args.llm_extra_body,
            resolved_embedding_base_url,
            resolved_embedding_api_key,
            resolved_embedding_model,
            args.embedding_dimensions,
            args.client_api_key,
            args.provider_timeout,
            args.is_graph,
            tls_cert,
            tls_key,
            Path(sys.executable),
        )
    )

    process = start_maxscale(config_path, args.maxscale_prefix, build_maxscale_env(args))
    try:
        wait_for_url(
            f"https://127.0.0.1:{http_port}/v1/ping/",
            headers={"Authorization": f"Token {args.client_api_key}"},
            timeout=30,
            cafile=tls_cert,
        )

        child_env = build_child_env(args, http_port, tls_cafile)

        add_cmd = [
            "/workspaces/mem0/.venv/bin/python",
            "run_experiments.py",
            "--technique_type",
            "mem0",
            "--method",
            "add",
            "--data_path",
            str(eval_dataset_path),
            "--max_workers",
            "1",
        ]
        if args.is_graph:
            add_cmd.append("--is_graph")
        run_command(add_cmd, cwd=args.eval_root, env=child_env)

        search_result_path = results_dir / f"mem0_results_top_{args.top_k}_filter_False_{graph_suffix(args)}.json"
        search_cmd = [
            "/workspaces/mem0/.venv/bin/python",
            "run_experiments.py",
            "--technique_type",
            "mem0",
            "--method",
            "search",
            "--data_path",
            str(eval_dataset_path),
            "--top_k",
            str(args.top_k),
            "--output_folder",
            str(results_dir),
        ]
        if args.is_graph:
            search_cmd.append("--is_graph")
        run_command(search_cmd, cwd=args.eval_root, env=child_env)

        official_scores_path = results_dir / "mem0_official_qa_scores.json"
        run_command(
            [
                "/workspaces/mem0/.venv/bin/python",
                str(OFFICIAL_SCORER),
                "--input-file",
                str(search_result_path),
                "--output-file",
                str(official_scores_path),
            ],
            cwd=Path("/workspaces/maxscale"),
            env=child_env,
        )

        report = {
            "run_root": str(run_root),
            "conversation_offset": conversation_offset,
            "conversation_count": conversation_count,
            "shard_index": shard_index,
            "pg_database": pg_database,
            "search_results_path": str(search_result_path),
            "official_scores_path": str(official_scores_path),
            "official_summary": collect_official_summary(official_scores_path),
            "graph_enabled": args.is_graph,
        }

        if not args.skip_legacy_evals:
            metrics_path = results_dir / "mem0_metrics.json"
            run_command(
                [
                    "/workspaces/mem0/.venv/bin/python",
                    "evals.py",
                    "--input_file",
                    str(search_result_path),
                    "--output_file",
                    str(metrics_path),
                    "--max_workers",
                    "1",
                ],
                cwd=args.eval_root,
                env=child_env,
            )
            report["legacy_metrics_path"] = str(metrics_path)
            report["legacy_summary"] = collect_summary(metrics_path)

        report_path = run_root / "run_report.json"
        write_json(report_path, report)
        print(json.dumps(report, indent=2))
        return report
    finally:
        stop_maxscale(run_root)
        if embedding_server:
            embedding_server.stop()
        if process.poll() is None:
            try:
                process.terminate()
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


def load_conversation_count(dataset_path: Path) -> int:
    return len(read_json(dataset_path))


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


def shard_is_complete(shard_root: Path) -> bool:
    report_path = shard_root / "run_report.json"
    if not report_path.exists():
        return False

    report = read_json(report_path)
    required_paths = [
        Path(report["search_results_path"]),
        Path(report["official_scores_path"]),
    ]
    return all(path.exists() for path in required_paths)


def merge_shard_results(run_root: Path) -> tuple[dict[str, list[dict]], list[int]]:
    merged: dict[str, list[dict]] = {}
    completed_indices: list[int] = []

    for report_path in sorted((run_root / "shards").glob("*/run_report.json")):
        report = read_json(report_path)
        search_results = read_json(Path(report["search_results_path"]))
        conversation_offset = int(report["conversation_offset"])

        for local_key, items in search_results.items():
            global_key = str(conversation_offset + int(local_key))
            merged[global_key] = items
            completed_indices.append(conversation_offset + int(local_key))

    return merged, sorted(set(completed_indices))


def write_aggregate_report(
    args: argparse.Namespace,
    run_root: Path,
    total_conversations: int,
) -> dict[str, object]:
    merged_results, completed_indices = merge_shard_results(run_root)
    results_dir = run_root / "results"
    results_dir.mkdir(parents=True, exist_ok=True)
    aggregated_search_path = results_dir / f"mem0_results_top_{args.top_k}_filter_False_{graph_suffix(args)}.json"
    write_json(aggregated_search_path, merged_results)

    official_scores_path = results_dir / "mem0_official_qa_scores.json"
    run_command(
        [
            "/workspaces/mem0/.venv/bin/python",
            str(OFFICIAL_SCORER),
            "--input-file",
            str(aggregated_search_path),
            "--output-file",
            str(official_scores_path),
        ],
        cwd=Path("/workspaces/maxscale"),
        env=scrub_proxy_env(),
    )

    missing_indices = [index for index in range(total_conversations) if index not in set(completed_indices)]
    report = {
        "run_root": str(run_root),
        "total_conversations": total_conversations,
        "completed_conversations": completed_indices,
        "missing_conversations": missing_indices,
        "complete": not missing_indices,
        "search_results_path": str(aggregated_search_path),
        "official_scores_path": str(official_scores_path),
        "official_summary": collect_official_summary(official_scores_path),
        "graph_enabled": args.is_graph,
    }
    write_json(run_root / "aggregate_report.json", report)
    print(json.dumps(report, indent=2))
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="Run a hosted LoCoMo evaluation against MaxScale mem0.")
    parser.add_argument("--dataset-path", type=Path, default=DEFAULT_DATASET)
    parser.add_argument("--eval-root", type=Path, default=DEFAULT_EVAL_ROOT)
    parser.add_argument("--output-root", type=Path, default=DEFAULT_OUTPUT_ROOT)
    parser.add_argument("--run-id", default=DEFAULT_RUN_ID)
    parser.add_argument("--http-port", type=int, default=8081)
    parser.add_argument("--admin-port", type=int, default=18897)
    parser.add_argument("--maxscale-prefix", type=Path, default=DEFAULT_MAXSCALE_PREFIX)
    parser.add_argument("--maxscale-router", choices=["mem0wrap"], default="mem0wrap")
    parser.add_argument("--maxscale-threads", type=int, default=4)
    parser.add_argument("--embedding-port", type=int, default=18580)
    parser.add_argument("--embedding-dimensions", type=int, default=2)
    parser.add_argument("--full-dataset", action="store_true")
    parser.add_argument("--conversation-offset", type=int, default=0)
    parser.add_argument("--conversation-limit", type=int, default=1)
    parser.add_argument("--session-limit", type=int, default=2)
    parser.add_argument("--question-limit", type=int, default=5)
    parser.add_argument("--turn-limit", type=int, default=None)
    parser.add_argument("--shard-size", type=int, default=0)
    parser.add_argument("--shard-start", type=int, default=0)
    parser.add_argument("--shard-count", type=int, default=None)
    parser.add_argument("--parallel-shards", type=int, default=1)
    parser.add_argument("--force-rerun-shards", action="store_true")
    parser.add_argument("--top-k", type=int, default=15)
    parser.add_argument("--is-graph", action="store_true")
    parser.add_argument("--provider-timeout", default="120s")
    parser.add_argument("--provider-max-retries", type=int, default=DEFAULT_PROVIDER_MAX_RETRIES)
    parser.add_argument("--provider-base-delay-seconds", type=float, default=DEFAULT_PROVIDER_BASE_DELAY_SECONDS)
    parser.add_argument("--provider-max-delay-seconds", type=float, default=DEFAULT_PROVIDER_MAX_DELAY_SECONDS)
    parser.add_argument("--reset-schema", action="store_true")
    parser.add_argument("--skip-legacy-evals", action="store_true")
    parser.add_argument("--client-api-key", default=DEFAULT_MEM0WRAP_CLIENT_API_KEY)
    parser.add_argument("--pg-database", default=os.getenv("PG_BACKEND_DATABASE", "test"))
    parser.add_argument("--pg-database-prefix", default=None)
    parser.add_argument("--llm-provider-file", type=Path, default=None)
    parser.add_argument("--llm-base-url", default="https://api.deepseek.com/v1")
    parser.add_argument("--llm-api-key", default=os.getenv("MEM0_LLM_API_KEY") or os.getenv("DEEPSEEK_API_KEY", ""))
    parser.add_argument("--llm-model", default="deepseek-chat")
    parser.add_argument("--llm-extra-body", default="")
    parser.add_argument("--embedding-provider-file", type=Path, default=None)
    parser.add_argument("--embedding-base-url", default=None)
    parser.add_argument("--embedding-api-key", default=None)
    parser.add_argument("--embedding-model", default=None)
    parser.add_argument("--judge-provider-file", type=Path, default=None)
    parser.add_argument("--judge-base-url", default=None)
    parser.add_argument("--judge-api-key", default=None)
    parser.add_argument("--judge-model", default=None)
    parser.add_argument("--judge-extra-body", default="")
    parser.add_argument("--answer-extra-body", default="")
    parser.add_argument("--unique-speakers", action=argparse.BooleanOptionalAction, default=True)
    args = parser.parse_args()

    args.llm_base_url, args.llm_api_key = apply_provider_file(
        args.llm_provider_file, args.llm_base_url, args.llm_api_key)
    args.embedding_base_url, args.embedding_api_key = apply_provider_file(
        args.embedding_provider_file, args.embedding_base_url, args.embedding_api_key)
    args.judge_base_url, args.judge_api_key = apply_provider_file(
        args.judge_provider_file, args.judge_base_url, args.judge_api_key)
    args.llm_base_url = normalize_provider_url(args.llm_base_url)
    if args.embedding_base_url:
        args.embedding_base_url = normalize_provider_url(args.embedding_base_url)
    if args.judge_base_url:
        args.judge_base_url = normalize_provider_url(args.judge_base_url)
    args.llm_extra_body = with_deepseek_disabled_thinking(args.llm_base_url, args.llm_model, args.llm_extra_body)

    require(args.dataset_path.exists(), f"Dataset file not found: {args.dataset_path}")
    require(args.eval_root.exists(), f"Evaluation root not found: {args.eval_root}")
    require(
        args.llm_api_key,
        "LLM API key is required. Pass --llm-api-key or set the provider-specific environment variable first.",
    )
    require(OFFICIAL_SCORER.exists(), f"Official LoCoMo scorer not found: {OFFICIAL_SCORER}")
    require((args.maxscale_prefix / "bin/maxscale").exists(), f"MaxScale binary not found below {args.maxscale_prefix}")
    require(args.parallel_shards >= 1, "--parallel-shards must be >= 1")
    require(args.maxscale_threads >= 1, "--maxscale-threads must be >= 1")
    require(is_mem0wrap_api_key(args.client_api_key), "--client-api-key must be a valid mem0wrap key hash token")

    if args.full_dataset:
        args.conversation_offset = 0
        args.conversation_limit = None
        args.session_limit = None
        args.question_limit = None
        args.turn_limit = None
        if args.shard_size == 0:
            args.shard_size = 1

    use_external_embedding = bool(args.embedding_base_url or args.embedding_model or args.embedding_api_key)
    embedding_base_url = args.embedding_base_url
    embedding_api_key = args.embedding_api_key
    embedding_model = args.embedding_model

    if use_external_embedding:
        require(embedding_base_url, "External embedding mode requires --embedding-base-url.")
        require(embedding_model, "External embedding mode requires --embedding-model.")
        embedding_api_key = embedding_api_key or args.llm_api_key
        require(embedding_api_key, "External embedding mode requires --embedding-api-key or --llm-api-key.")

    run_root = args.output_root / args.run_id
    run_root.mkdir(parents=True, exist_ok=True)
    if args.shard_size > 0:
        total_conversations = load_conversation_count(args.dataset_path)
        shard_specs = build_shard_specs(total_conversations, args.shard_size)
        shard_specs = shard_specs[args.shard_start :]
        if args.shard_count is not None:
            shard_specs = shard_specs[: args.shard_count]

        jobs = []
        for shard_index, conversation_offset, conversation_count in shard_specs:
            shard_root = run_root / "shards" / shard_dir_name(shard_index, conversation_offset, conversation_count)
            shard_root.mkdir(parents=True, exist_ok=True)

            if not args.force_rerun_shards and shard_is_complete(shard_root):
                print(
                    f"Skipping completed shard {shard_index}: "
                    f"conversations {conversation_offset}-{conversation_offset + conversation_count - 1}"
                )
                continue

            eval_dataset_path = build_eval_dataset(
                args.dataset_path,
                shard_root / "locomo_eval.json",
                conversation_offset,
                conversation_count,
                args.session_limit,
                args.question_limit,
                args.turn_limit,
                args.unique_speakers,
            )
            jobs.append((shard_index, conversation_offset, conversation_count, shard_root, eval_dataset_path))

        failed_shards: dict[int, str] = {}

        if args.parallel_shards == 1:
            for shard_index, conversation_offset, conversation_count, shard_root, eval_dataset_path in jobs:
                try:
                    run_single_job(
                        args,
                        shard_root,
                        eval_dataset_path,
                        use_external_embedding,
                        embedding_base_url,
                        embedding_api_key,
                        embedding_model,
                        reset_schema_first=True,
                        conversation_offset=conversation_offset,
                        conversation_count=conversation_count,
                        shard_index=shard_index,
                    )
                    print(f"Completed shard {shard_index}")
                except Exception as exc:
                    failed_shards[shard_index] = f"{type(exc).__name__}: {exc}"
                    print(f"Shard {shard_index} failed: {failed_shards[shard_index]}")
                    print(traceback.format_exc())
        else:
            with ThreadPoolExecutor(max_workers=min(args.parallel_shards, len(jobs) or 1)) as executor:
                futures = {
                    executor.submit(
                        run_single_job,
                        args,
                        shard_root,
                        eval_dataset_path,
                        use_external_embedding,
                        embedding_base_url,
                        embedding_api_key,
                        embedding_model,
                        reset_schema_first=True,
                        conversation_offset=conversation_offset,
                        conversation_count=conversation_count,
                        shard_index=shard_index,
                    ): shard_index
                    for shard_index, conversation_offset, conversation_count, shard_root, eval_dataset_path in jobs
                }
                for future in as_completed(futures):
                    shard_index = futures[future]
                    try:
                        future.result()
                        print(f"Completed shard {shard_index}")
                    except Exception as exc:
                        failed_shards[shard_index] = f"{type(exc).__name__}: {exc}"
                        print(f"Shard {shard_index} failed: {failed_shards[shard_index]}")
                        print(traceback.format_exc())

        write_aggregate_report(args, run_root, total_conversations)
        if failed_shards:
            failed_list = ", ".join(
                f"{shard}:{message}" for shard, message in sorted(failed_shards.items())
            )
            raise RuntimeError(f"One or more shards failed: {failed_list}")
        return 0

    eval_dataset_path = build_eval_dataset(
        args.dataset_path,
        run_root / "locomo_eval.json",
        args.conversation_offset,
        args.conversation_limit,
        args.session_limit,
        args.question_limit,
        args.turn_limit,
        args.unique_speakers,
    )
    conversation_count = args.conversation_limit or load_conversation_count(eval_dataset_path)
    run_single_job(
        args,
        run_root,
        eval_dataset_path,
        use_external_embedding,
        embedding_base_url,
        embedding_api_key,
        embedding_model,
        reset_schema_first=args.reset_schema,
        conversation_offset=args.conversation_offset,
        conversation_count=conversation_count,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
