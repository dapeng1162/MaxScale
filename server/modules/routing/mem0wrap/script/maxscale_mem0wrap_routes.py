from __future__ import annotations

import json
import inspect
import os
import re
import sys
from typing import Any

from maxscale_mem0wrap_backend_context import RequestContext, activate_context
from maxscale_mem0wrap_stores import (
    MaxScalePostgresConnection,
    MaxScalePostgresGraphStore,
    MaxScalePostgresHistoryStore,
    MaxScalePostgresVectorStore,
)
from maxscale_mem0wrap_tracing import extract_context, set_span_error, span_kind, start_span


_MEMORY_ID_PATH = re.compile(r"^/v[13]/memories/([^/]+)/?$")
_MEMORY_HISTORY_PATH = re.compile(r"^/v[13]/memories/([^/]+)/history/?$")
_ENTITY_PATH = re.compile(r"^/v2/entities/([^/]+)/([^/]+)/?$")
_SCOPE_KEYS = ("user_id", "agent_id", "run_id")
_CONTROL_KEYS = {
    "async_mode",
    "enable_graph",
    "filters",
    "limit",
    "org_id",
    "output_format",
    "page",
    "page_size",
    "project_id",
    "query",
    "threshold",
    "top_k",
}
_COLLECTION_ROUTES = {
    ("GET", "/v1/ping/"): "_handle_ping",
    ("POST", "/v1/memories/"): "_handle_add",
    ("POST", "/v3/memories/add/"): "_handle_add",
    ("POST", "/v2/memories/"): "_handle_get_all",
    ("GET", "/v1/memories/"): "_handle_get_all",
    ("GET", "/v3/memories/"): "_handle_get_all",
    ("POST", "/v3/memories/"): "_handle_get_all",
    ("POST", "/v2/memories/search/"): "_handle_search",
    ("POST", "/v1/memories/search/"): "_handle_search",
    ("POST", "/v3/memories/search/"): "_handle_search",
    ("POST", "/v1/search/"): "_handle_search",
    ("POST", "/search/"): "_handle_search",
    ("DELETE", "/v1/memories/"): "_handle_delete_all",
    ("GET", "/v1/entities/"): "_handle_entities",
    ("POST", "/v1/memories/reset/"): "_handle_reset",
    ("POST", "/v1/reset/"): "_handle_reset",
    ("POST", "/reset/"): "_handle_reset",
}
_SESSION_TIMESTAMP_MARKER = "[Session timestamp:"
_FACT_EXTRACTION_PROMPT = """
You are extracting long-term memory facts from LoCoMo conversation messages.

Follow the output JSON schema required by the system prompt. Do not introduce
alternate top-level keys.

Rules:
- Generate facts solely from USER messages. Do not extract facts from assistant or system messages.
- Input messages may contain a line like "[Session timestamp: 1:56 pm on 8 May, 2023]".
- Use the session timestamp only to resolve relative time expressions from the user's message, such as "yesterday", "last week", or "next month".
- Never use the current date, system date, wall-clock date, or today's date.
- If a date is not stated or inferable from the user message plus the session timestamp, do not invent a date.
- Do not store the session timestamp as a standalone fact.
- Preserve named people, places, relationships, events, preferences, plans, goals, and emotional context.
- Include dates in facts only when the input supports them.
- If there is no relevant personal fact, return an empty memory list using the system prompt's schema.
"""


def _json_response(status: int, body: Any) -> dict[str, Any]:
    return {
        "status": status,
        "headers": {"content-type": "application/json"},
        "body": json.dumps(body, separators=(",", ":"), default=str),
    }


def _error_response(status: int, message: str) -> dict[str, Any]:
    return _json_response(status, {"error": "mem0wrap_worker_error", "message": message})


def _with_session_timestamp(messages: Any, metadata: dict[str, Any] | None) -> Any:
    timestamp = (metadata or {}).get("timestamp")
    if not timestamp:
        return messages

    def add_prefix(message: dict[str, Any]) -> dict[str, Any]:
        content = message.get("content")
        if not isinstance(content, str) or _SESSION_TIMESTAMP_MARKER in content:
            return message
        updated = dict(message)
        updated["content"] = f"[Session timestamp: {timestamp}]\n{content}"
        return updated

    if isinstance(messages, dict):
        return add_prefix(messages)
    if isinstance(messages, list):
        return [add_prefix(message) if isinstance(message, dict) else message for message in messages]
    return messages


def _first_messages_arg(args, kwargs):
    messages = kwargs.get("messages")
    if messages is None and args:
        messages = args[0]
    return messages if isinstance(messages, list) else []


def _llm_request_attributes(model: str, args, kwargs) -> dict[str, Any]:
    messages = _first_messages_arg(args, kwargs)
    extra_body = kwargs.get("extra_body") if isinstance(kwargs.get("extra_body"), dict) else {}
    thinking = extra_body.get("thinking") if isinstance(extra_body.get("thinking"), dict) else {}
    attrs = {
        "mem0.llm.operation": "generate_response",
        "gen_ai.request.model": model,
        "gen_ai.request.message_count": len(messages),
        "mem0.llm.args.count": len(args),
        "mem0.llm.kwargs.count": len(kwargs),
    }
    if thinking.get("type"):
        attrs["gen_ai.request.thinking_type"] = thinking["type"]
    for key in ("tools", "response_format", "stream", "temperature", "max_tokens", "top_p", "tool_choice"):
        if key in kwargs and kwargs[key] is not None:
            attrs[f"gen_ai.request.{key}"] = _safe_attribute_value(kwargs[key])
    return attrs


def _safe_attribute_value(value):
    if isinstance(value, (str, bool, int, float)):
        return value
    if isinstance(value, (list, tuple, set, dict)):
        return len(value)
    return type(value).__name__


def _llm_base_url(wrapped) -> str:
    client = getattr(wrapped, "client", None)
    base_url = getattr(client, "base_url", None)
    if base_url:
        return str(base_url)
    config = getattr(wrapped, "config", None)
    return str(getattr(config, "openai_base_url", "") or "")


def _deepseek_v4_thinking_type() -> str:
    value = os.environ.get("MEM0WRAP_DEEPSEEK_THINKING", os.environ.get("DEEPSEEK_THINKING", "disabled"))
    value = value.strip().lower()
    if value in {"enabled", "disabled"}:
        return value
    return "disabled"


def _with_deepseek_v4_thinking(wrapped, model: str, kwargs: dict[str, Any]) -> dict[str, Any]:
    if not model.lower().startswith("deepseek-v4-") or "api.deepseek.com" not in _llm_base_url(wrapped).lower():
        return kwargs

    updated = dict(kwargs)
    extra_body = updated.get("extra_body") if isinstance(updated.get("extra_body"), dict) else {}
    extra_body = dict(extra_body)
    extra_body["thinking"] = {"type": _deepseek_v4_thinking_type()}
    updated["extra_body"] = extra_body
    return updated


class _TracedEmbeddingModel:
    def __init__(self, wrapped, model: str, dimensions: int) -> None:
        self._wrapped = wrapped
        self._model = model
        self._dimensions = dimensions

    def __getattr__(self, name: str):
        return getattr(self._wrapped, name)

    def embed(self, text, memory_action=None):
        with start_span(
            "mem0.embedding.embed",
            attributes={
                "mem0.embedding.operation": "embed",
                "mem0.memory_action": memory_action,
                "gen_ai.request.model": self._model,
                "mem0.embedding.dimensions": self._dimensions,
            },
        ):
            return self._wrapped.embed(text, memory_action)

    def embed_batch(self, texts, memory_action="add"):
        with start_span(
            "mem0.embedding.batch",
            attributes={
                "mem0.embedding.operation": "embed_batch",
                "mem0.memory_action": memory_action,
                "gen_ai.request.model": self._model,
                "mem0.embedding.dimensions": self._dimensions,
                "mem0.embedding.batch_size": len(texts or []),
            },
        ):
            return self._wrapped.embed_batch(texts, memory_action)


class _TracedLlm:
    def __init__(self, wrapped, model: str) -> None:
        self._wrapped = wrapped
        self._model = model

    def __getattr__(self, name: str):
        return getattr(self._wrapped, name)

    def generate_response(self, *args, **kwargs):
        kwargs = _with_deepseek_v4_thinking(self._wrapped, self._model, kwargs)
        attributes = _llm_request_attributes(self._model, args, kwargs)
        with start_span(
            "mem0.llm.generate",
            attributes=attributes,
        ):
            return self._wrapped.generate_response(*args, **kwargs)


class MaxScaleMem0Runtime:
    def __init__(self, mem0_source_dir: str) -> None:
        self.mem0_source_dir = mem0_source_dir
        self.connection = MaxScalePostgresConnection()
        self._memory = None
        self._memory_key = None

    def configure(self, context: RequestContext) -> None:
        self._validate_context(context)
        if os.environ.get("MEM0WRAP_WORKER_MOCK") == "1":
            return
        self.connection.configure(context)
        self._memory_for(context)

    def handle(self, context: RequestContext, request: dict[str, Any]) -> dict[str, Any]:
        trace_context = request.get("trace_context") if isinstance(request.get("trace_context"), dict) else None
        span_context = extract_context(trace_context)
        with start_span(
            "mem0wrap.worker.request",
            context=span_context,
            kind=span_kind("CONSUMER"),
            attributes={
                "mem0.request_id": request.get("request_id"),
                "http.request.method": request.get("method"),
                "url.path": request.get("path"),
                "mem0.shard.id": context.tenant.shard_id,
                "db.namespace": context.endpoint.database,
            },
        ) as span:
            if os.environ.get("MEM0WRAP_WORKER_MOCK") == "1":
                return self._mock_response(context, request)
            try:
                with activate_context(context):
                    with self.connection.request_transaction(context):
                        return self._dispatch(self._memory_for(context), request)
            except ValueError as exc:
                set_span_error(span, str(exc))
                return _error_response(400, str(exc))
            except Exception as exc:
                set_span_error(span, str(exc))
                return _error_response(500, str(exc))

    def _memory_for(self, context: RequestContext):
        key = (
            context.providers.llm_base_url,
            context.providers.llm_api_key,
            context.providers.llm_model,
            context.providers.embedding_base_url,
            context.providers.embedding_api_key,
            context.providers.embedding_model,
            context.providers.embedding_dimensions,
            context.providers.enable_graph,
        )
        if self._memory is not None and self._memory_key == key:
            return self._memory

        self._load_mem0_source()
        from mem0.configs.base import MemoryConfig
        from mem0.memory.main import Memory
        from mem0.utils.factory import EmbedderFactory, LlmFactory

        config = MemoryConfig(**self._memory_config(context))
        memory = Memory.__new__(Memory)
        memory.config = config
        memory.embedding_model = _TracedEmbeddingModel(
            EmbedderFactory.create(
                config.embedder.provider,
                config.embedder.config,
                config.vector_store.config,
            ),
            context.providers.embedding_model,
            context.providers.embedding_dimensions,
        )
        memory.vector_store = MaxScalePostgresVectorStore(
            collection_name=config.vector_store.config.collection_name,
            embedding_model_dims=context.providers.embedding_dimensions,
        )
        memory.llm = _TracedLlm(LlmFactory.create(config.llm.provider, config.llm.config),
                                context.providers.llm_model)
        memory.db = MaxScalePostgresHistoryStore()
        memory.collection_name = config.vector_store.config.collection_name
        memory.api_version = config.version
        memory.custom_instructions = getattr(config, "custom_instructions", None)
        memory.custom_fact_extraction_prompt = getattr(config, "custom_fact_extraction_prompt", None)
        memory.custom_update_memory_prompt = getattr(config, "custom_update_memory_prompt", None)
        memory.reranker = None
        memory._entity_store = None
        memory.enable_graph = context.providers.enable_graph
        memory.graph = None
        memory.graph_store = MaxScalePostgresGraphStore(self.connection)
        self._memory = memory
        self._memory_key = key
        return memory

    def _memory_config(self, context: RequestContext) -> dict[str, Any]:
        return {
            "version": "v1.1",
            "vector_store": {
                "provider": "pgvector",
                "config": {
                    "host": context.endpoint.address,
                    "port": context.endpoint.port,
                    "dbname": context.endpoint.database,
                    "user": context.endpoint.backend_user or "mem0wrap",
                    "password": context.endpoint.backend_password or "mem0wrap",
                    "collection_name": "memories",
                    "embedding_model_dims": context.providers.embedding_dimensions,
                },
            },
            "llm": {
                "provider": "openai",
                "config": {
                    "api_key": context.providers.llm_api_key or None,
                    "model": context.providers.llm_model or None,
                    "openai_base_url": context.providers.llm_base_url or None,
                },
            },
            "embedder": {
                "provider": "openai",
                "config": {
                    "api_key": context.providers.embedding_api_key or None,
                    "model": context.providers.embedding_model or None,
                    "openai_base_url": context.providers.embedding_base_url or None,
                    "embedding_dims": context.providers.embedding_dimensions,
                },
            },
            "history_db_path": ":memory:",
            "custom_instructions": _FACT_EXTRACTION_PROMPT,
            "custom_fact_extraction_prompt": _FACT_EXTRACTION_PROMPT,
        }

    def _dispatch(self, memory, request: dict[str, Any]) -> dict[str, Any]:
        method = str(request.get("method") or "GET").upper()
        path = self._normalize_path(str(request.get("path") or ""))
        query = request.get("query") or {}
        body = self._decode_body(request.get("body") or "")

        collection_response = self._dispatch_collection_route(memory, method, path, query, body)
        if collection_response is not None:
            return collection_response

        entity_match = _ENTITY_PATH.match(path)
        if method == "DELETE" and entity_match:
            return _json_response(200, self._delete_entity(memory, entity_match.group(1), entity_match.group(2)))

        history_match = _MEMORY_HISTORY_PATH.match(path)
        if method == "GET" and history_match:
            return _json_response(200, memory.history(memory_id=history_match.group(1)))

        memory_match = _MEMORY_ID_PATH.match(path)
        if memory_match:
            return self._dispatch_memory_id(memory, method, memory_match.group(1), body)

        return _error_response(404, f"Unsupported mem0 path: {method} {path}")

    def _dispatch_collection_route(
        self, memory, method: str, path: str, query: dict[str, Any], body: dict[str, Any]
    ) -> dict[str, Any] | None:
        handler_name = _COLLECTION_ROUTES.get((method, path))
        return getattr(self, handler_name)(memory, query, body) if handler_name else None

    def _handle_ping(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        return _json_response(200, {"ok": True, "org_id": "maxscale", "project_id": "mem0wrap"})

    def _handle_add(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        enable_graph = self._graph_enabled(memory, body)
        with start_span(
            "mem0.add",
            attributes={
                "mem0.operation": "add",
                "mem0.infer": bool(body.get("infer", True)),
                "mem0.memory_type": body.get("memory_type"),
                "mem0.enable_graph": enable_graph,
            },
        ):
            result = memory.add(**self._add_args(body))
            if enable_graph:
                memory.graph_store.add_from_results(result, self._scoped_args(body))
            return _json_response(200, result)

    def _handle_get_all(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        return _json_response(200, self._get_all(memory, query, body))

    def _handle_search(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        enable_graph = self._graph_enabled(memory, body)
        if enable_graph:
            memory.graph_store.touch("search", self._scoped_args(body))
        result = memory.search(**self._search_args(memory, body))
        if enable_graph and isinstance(result, dict):
            relations = memory.graph_store.search(
                body.get("query") or "",
                self._scoped_args(body),
                result.get("results") if isinstance(result.get("results"), list) else [],
                self._limit(body, 100),
            )
            result = {**result, "relations": relations}
        return _json_response(200, result)

    def _handle_delete_all(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        result = self._delete_all(memory, query)
        if getattr(memory, "enable_graph", False):
            memory.graph_store.delete_scope(self._scoped_args(query))
        return _json_response(200, result)

    def _handle_entities(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        return _json_response(200, self._entities(memory))

    def _handle_reset(self, memory, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        memory.reset()
        if getattr(memory, "enable_graph", False):
            memory.graph_store.reset()
        return _json_response(200, {"message": "All memories reset"})

    def _dispatch_memory_id(self, memory, method: str, memory_id: str, body: dict[str, Any]) -> dict[str, Any]:
        if method == "GET":
            return _json_response(200, memory.get(memory_id))
        if method == "PUT":
            return _json_response(200, memory.update(memory_id=memory_id, data=body.get("text"), metadata=body.get("metadata")))
        if method == "DELETE":
            memory.delete(memory_id=memory_id)
            if getattr(memory, "enable_graph", False):
                memory.graph_store.delete_memory(memory_id)
            return _json_response(200, {"message": "Memory deleted successfully"})
        return _error_response(405, f"Unsupported method for memory id route: {method}")

    def _get_all(self, memory, query: dict[str, Any], body: dict[str, Any]) -> Any:
        values = self._request_values(query, body)
        args = self._scope_and_filter_args(values, memory.get_all)
        args[self._limit_keyword(memory.get_all)] = self._limit(values, 100)
        return memory.get_all(**args)

    def _serialize(self, row) -> dict[str, Any]:
        payload = getattr(row, "payload", None) or {}
        return {
            "id": getattr(row, "id", None),
            "memory": payload.get("data"),
            "metadata": {k: v for k, v in payload.items() if k not in {"data", "hash", "created_at", "updated_at"}},
            "created_at": payload.get("created_at"),
            "updated_at": payload.get("updated_at"),
        }

    def _add_args(self, body: dict[str, Any]) -> dict[str, Any]:
        if "messages" not in body:
            raise ValueError("messages is required")
        args = {key: value for key, value in body.items() if key in {
            "messages", "user_id", "agent_id", "run_id", "metadata", "infer", "memory_type", "prompt"
        }}
        if args.get("infer", True):
            args["messages"] = _with_session_timestamp(args["messages"], args.get("metadata"))
        return args

    def _search_args(self, memory, body: dict[str, Any]) -> dict[str, Any]:
        if "query" not in body:
            raise ValueError("query is required")
        args = {"query": body["query"], **self._scope_and_filter_args(body, memory.search)}
        limit_keyword = self._limit_keyword(memory.search)
        args[limit_keyword] = self._limit(body, 100)
        if body.get("threshold") is not None:
            args["threshold"] = body["threshold"]
        elif limit_keyword == "top_k":
            args["threshold"] = 0.0
        return args

    def _delete_all(self, memory, query: dict[str, Any]) -> dict[str, Any]:
        args = self._scoped_args(query)
        if not args:
            raise ValueError("delete_all requires user_id, agent_id, or run_id")
        return memory.delete_all(**args)

    def _graph_enabled(self, memory, values: dict[str, Any]) -> bool:
        return bool(getattr(memory, "enable_graph", False) or values.get("enable_graph"))

    def _entities(self, memory) -> dict[str, Any]:
        seen = set()
        results = []
        for row in memory.vector_store.list(limit=10000)[0]:
            payload = getattr(row, "payload", None) or {}
            for entity_type, key in (("user", "user_id"), ("agent", "agent_id"), ("run", "run_id")):
                value = payload.get(key)
                entity = (entity_type, str(value)) if value else None
                if entity and entity not in seen:
                    seen.add(entity)
                    results.append({"type": entity_type, "name": str(value)})
        return {"results": results}

    def _delete_entity(self, memory, entity_type: str, name: str) -> dict[str, Any]:
        scope_key = {"user": "user_id", "agent": "agent_id", "run": "run_id"}.get(entity_type)
        if not scope_key:
            raise ValueError(f"unsupported entity type: {entity_type}")
        return memory.delete_all(**{scope_key: name})

    def _request_values(self, query: dict[str, Any], body: dict[str, Any]) -> dict[str, Any]:
        values = dict(query)
        values.update(body)
        return values

    def _scoped_args(self, values: dict[str, Any]) -> dict[str, Any]:
        filters = values.get("filters") if isinstance(values.get("filters"), dict) else {}
        return {
            key: values.get(key) or filters.get(key)
            for key in _SCOPE_KEYS
            if values.get(key) or filters.get(key)
        }

    def _metadata_filters(self, values: dict[str, Any]) -> dict[str, Any] | None:
        raw_filters = values.get("filters") if isinstance(values.get("filters"), dict) else {}
        filters = {key: value for key, value in raw_filters.items() if key not in _SCOPE_KEYS}
        for key, value in values.items():
            if key not in _SCOPE_KEYS and key not in _CONTROL_KEYS and value not in (None, ""):
                filters[key] = value
        return filters or None

    def _scope_and_filter_args(self, values: dict[str, Any], method=None) -> dict[str, Any]:
        scope_args = self._scoped_args(values)
        filters = self._metadata_filters(values)
        if method is not None and not self._accepts_scope_args(method):
            merged_filters = dict(filters or {})
            merged_filters.update(scope_args)
            return {"filters": merged_filters} if merged_filters else {}

        args = dict(scope_args)
        if filters:
            args["filters"] = filters
        return args

    def _limit_keyword(self, method) -> str:
        return "limit" if "limit" in inspect.signature(method).parameters else "top_k"

    def _accepts_scope_args(self, method) -> bool:
        params = inspect.signature(method).parameters
        return any(key in params for key in _SCOPE_KEYS)

    def _limit(self, values: dict[str, Any], default: int) -> int:
        return int(values.get("limit") or values.get("top_k") or default)

    def _decode_body(self, raw: str) -> dict[str, Any]:
        if not raw:
            return {}
        value = json.loads(raw)
        if not isinstance(value, dict):
            raise ValueError("request body must be a JSON object")
        return value

    def _normalize_path(self, path: str) -> str:
        if not path.startswith("/"):
            path = "/" + path
        return path if path.endswith("/") else path + "/"

    def _load_mem0_source(self) -> None:
        if self.mem0_source_dir and self.mem0_source_dir not in sys.path:
            sys.path.insert(0, self.mem0_source_dir)

    def _validate_context(self, context: RequestContext) -> None:
        missing = []
        if not context.endpoint.address:
            missing.append("endpoint.address")
        if not context.endpoint.port:
            missing.append("endpoint.port")
        if not context.endpoint.database:
            missing.append("endpoint.database")
        if not context.tenant.schema:
            missing.append("tenant.schema")
        if not context.tenant.role:
            missing.append("tenant.role")
        if missing:
            raise ValueError("missing worker context fields: " + ", ".join(missing))

    def _mock_response(self, context: RequestContext, request: dict[str, Any]) -> dict[str, Any]:
        return _json_response(200, {
            "router": "mem0wrap",
            "mode": "worker_mock",
            "connect_count": self.connection.connect_count,
            "route": {
                "generation": context.generation,
                "shard_id": context.tenant.shard_id,
                "server": context.endpoint.server_name,
                "shard_database": context.endpoint.database,
                "tenant_schema": context.tenant.schema,
                "tenant_role": context.tenant.role,
            },
            "request": {
                "method": request.get("method"),
                "path": request.get("path"),
                "body": request.get("body"),
            },
        })
