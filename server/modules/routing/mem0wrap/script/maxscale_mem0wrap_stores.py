from __future__ import annotations

import json
import logging
import re
import uuid
from contextlib import contextmanager
from dataclasses import dataclass
from datetime import datetime, timezone
from typing import Any, Iterator

from maxscale_mem0wrap_backend_context import RequestContext, current_context, current_cursor
from maxscale_mem0wrap_tracing import start_span


logger = logging.getLogger(__name__)


try:
    import psycopg
    from psycopg.types.json import Json

    PSYCOPG_VERSION = 3
except ImportError:
    try:
        import psycopg2
        from psycopg2.extras import Json

        PSYCOPG_VERSION = 2
    except ImportError:
        psycopg = None
        psycopg2 = None
        Json = None
        PSYCOPG_VERSION = 0


@dataclass
class OutputData:
    id: str | None
    score: float | None
    payload: dict[str, Any] | None


def quote_ident(identifier: str) -> str:
    return '"' + identifier.replace('"', '""') + '"'


def json_param(value: Any) -> Any:
    return Json(value) if Json is not None else json.dumps(value)


def cosine_distance_to_score(distance: float | None) -> float | None:
    if distance is None:
        return None
    return max(0.0, min(1.0, 1.0 - float(distance)))


def _current_schema(cursor) -> str:
    cursor.execute("SELECT current_schema()")
    return str(cursor.fetchone()[0])


def _bootstrap_error(message: str) -> RuntimeError:
    return RuntimeError(f"mem0wrap bootstrap missing required database object: {message}")


def _require_bootstrap_vector_type(cursor) -> None:
    cursor.execute("SELECT to_regtype('vector') IS NOT NULL")
    if not cursor.fetchone()[0]:
        raise _bootstrap_error("pgvector type 'vector' is not visible in the tenant search_path")


def _missing_bootstrap_relations(cursor, relation_names: list[str]) -> list[str]:
    missing = []
    for relation in relation_names:
        cursor.execute("SELECT to_regclass(%s) IS NOT NULL", (relation,))
        if not cursor.fetchone()[0]:
            missing.append(relation)
    return missing


class _TracedStoreMixin:
    _trace_role = "unknown"

    def __getattribute__(self, name: str):
        attr = object.__getattribute__(self, name)
        if name.startswith("_") or not callable(attr):
            return attr

        def traced(*args, **kwargs):
            role = object.__getattribute__(self, "_trace_role")
            attributes = {
                "mem0.store.role": role,
                "mem0.store.operation": name,
            }

            context = current_context.get()
            if context is not None:
                attributes["db.namespace"] = context.endpoint.database
                attributes["mem0.shard.id"] = context.tenant.shard_id

            collection = getattr(self, "collection_name", None)
            if collection:
                attributes["db.collection.name"] = collection

            with start_span(f"mem0.db.{role}.{name}", attributes=attributes):
                return attr(*args, **kwargs)

        return traced


class MaxScalePostgresConnection:
    def __init__(self) -> None:
        self._conn = None
        self._endpoint_key = None
        self.connect_count = 0

    def configure(self, context: RequestContext) -> None:
        key = (
            context.endpoint.address,
            context.endpoint.port,
            context.endpoint.database,
            context.endpoint.backend_user,
            context.endpoint.backend_password,
        )
        if self._endpoint_key == key and self._conn is not None:
            return
        self.close()
        self._conn = self._connect(context)
        self._endpoint_key = key
        self.connect_count += 1

    def close(self) -> None:
        if self._conn is not None:
            self._conn.close()
            self._conn = None
            self._endpoint_key = None

    @contextmanager
    def request_transaction(self, context: RequestContext) -> Iterator[Any]:
        with start_span(
            "mem0.db.transaction",
            attributes={
                "db.system.name": "postgresql",
                "db.namespace": context.endpoint.database,
                "server.address": context.endpoint.address,
                "server.port": context.endpoint.port,
                "mem0.shard.id": context.tenant.shard_id,
                "mem0.tenant.schema": context.tenant.schema,
            },
        ):
            self.configure(context)
            cursor = self._conn.cursor()
            token = current_cursor.set(cursor)
            try:
                cursor.execute("BEGIN")
                cursor.execute(f"SET LOCAL ROLE {quote_ident(context.tenant.role)}")
                cursor.execute(
                    "SELECT set_config('search_path', %s, true)",
                    (f"{quote_ident(context.tenant.schema)}, extensions",),
                )
                yield cursor
                self._conn.commit()
            except Exception:
                self._conn.rollback()
                raise
            finally:
                current_cursor.reset(token)
                cursor.close()

    def _connect(self, context: RequestContext):
        if PSYCOPG_VERSION == 3:
            return psycopg.connect(
                host=context.endpoint.address,
                port=context.endpoint.port,
                dbname=context.endpoint.database,
                user=context.endpoint.backend_user,
                password=context.endpoint.backend_password,
            )
        if PSYCOPG_VERSION == 2:
            return psycopg2.connect(
                host=context.endpoint.address,
                port=context.endpoint.port,
                dbname=context.endpoint.database,
                user=context.endpoint.backend_user,
                password=context.endpoint.backend_password,
            )
        raise RuntimeError("Neither psycopg nor psycopg2 is available")


class _CursorStore:
    def _cursor(self):
        cursor = current_cursor.get()
        if cursor is None:
            raise RuntimeError("mem0wrap storage access requires an active request transaction")
        return cursor


class MaxScalePostgresVectorStore(_TracedStoreMixin, _CursorStore):
    _trace_role = "vector"

    def __init__(self, collection_name: str = "memories", embedding_model_dims: int = 1536) -> None:
        self.collection_name = collection_name
        self.embedding_model_dims = embedding_model_dims

    def create_col(self, name=None, vector_size=None, distance=None) -> None:
        cursor = self._cursor()
        collection = name or self.collection_name
        _require_bootstrap_vector_type(cursor)
        missing = _missing_bootstrap_relations(cursor, [collection])
        if missing:
            schema = _current_schema(cursor)
            raise _bootstrap_error(f"vector table '{collection}' in tenant schema '{schema}'")

    def insert(self, vectors, payloads=None, ids=None) -> None:
        table = quote_ident(self.collection_name)
        rows = list(zip(ids or [], vectors or [], payloads or []))
        cursor = self._cursor()
        for vector_id, vector, payload in rows:
            cursor.execute(
                f"INSERT INTO {table} (id, vector, payload) VALUES (%s, %s, %s)",
                (vector_id, vector, json_param(payload)),
            )

    def search(self, query, vectors, limit=5, filters=None, top_k=None):
        table = quote_ident(self.collection_name)
        where, params = self._filter_clause(filters)
        row_limit = top_k if top_k is not None else limit
        cursor = self._cursor()
        cursor.execute(
            f"SELECT id, vector <=> %s::vector AS distance, payload FROM {table} {where} ORDER BY distance LIMIT %s",
            (vectors, *params, row_limit),
        )
        return [OutputData(id=str(row[0]), score=cosine_distance_to_score(row[1]), payload=row[2]) for row in cursor.fetchall()]

    def keyword_search(self, query: str, top_k: int = 5, filters: dict | None = None, limit: int | None = None):
        table = quote_ident(self.collection_name)
        where, params = self._filter_clause(filters, prefix="AND")
        row_limit = limit if limit is not None else top_k
        cursor = self._cursor()
        cursor.execute(
            f"""
            SELECT id, ts_rank_cd(to_tsvector('simple', payload->>'text_lemmatized'), plainto_tsquery('simple', %s)),
                   payload
            FROM {table}
            WHERE to_tsvector('simple', payload->>'text_lemmatized') @@ plainto_tsquery('simple', %s)
            {where}
            ORDER BY 2 DESC
            LIMIT %s
            """,
            (query, query, *params, row_limit),
        )
        return [OutputData(id=str(row[0]), score=float(row[1]), payload=row[2]) for row in cursor.fetchall()]

    def delete(self, vector_id) -> None:
        self._cursor().execute(f"DELETE FROM {quote_ident(self.collection_name)} WHERE id = %s", (vector_id,))

    def update(self, vector_id, vector=None, payload=None) -> None:
        table = quote_ident(self.collection_name)
        cursor = self._cursor()
        if vector is not None:
            cursor.execute(f"UPDATE {table} SET vector = %s WHERE id = %s", (vector, vector_id))
        if payload is not None:
            cursor.execute(f"UPDATE {table} SET payload = %s WHERE id = %s", (Json(payload), vector_id))

    def get(self, vector_id):
        cursor = self._cursor()
        cursor.execute(f"SELECT id, vector, payload FROM {quote_ident(self.collection_name)} WHERE id = %s", (vector_id,))
        row = cursor.fetchone()
        return OutputData(id=str(row[0]), score=None, payload=row[2]) if row else None

    def list_cols(self):
        cursor = self._cursor()
        cursor.execute("SELECT table_name FROM information_schema.tables WHERE table_schema = current_schema()")
        return [row[0] for row in cursor.fetchall()]

    def delete_col(self) -> None:
        self.create_col()
        self._cursor().execute(f"DELETE FROM {quote_ident(self.collection_name)}")

    def col_info(self):
        cursor = self._cursor()
        cursor.execute(f"SELECT COUNT(*) FROM {quote_ident(self.collection_name)}")
        return {"name": self.collection_name, "count": cursor.fetchone()[0]}

    def list(self, filters=None, limit=None, top_k=None):
        where, params = self._filter_clause(filters)
        row_limit = limit if limit is not None else (top_k or 100)
        cursor = self._cursor()
        cursor.execute(
            f"SELECT id, vector, payload FROM {quote_ident(self.collection_name)} {where} LIMIT %s",
            (*params, row_limit),
        )
        return [[OutputData(id=str(row[0]), score=None, payload=row[2]) for row in cursor.fetchall()]]

    def reset(self) -> None:
        self.delete_col()

    def search_batch(self, queries, vectors_list, top_k=1, filters=None):
        return [self.search(query, vectors, top_k=top_k, filters=filters) for query, vectors in zip(queries, vectors_list)]

    def _filter_clause(self, filters, prefix="WHERE"):
        if not filters:
            return "", []
        parts = []
        params = []
        for key, value in filters.items():
            parts.append("payload->>%s = %s")
            params.extend([key, str(value)])
        return f"{prefix} " + " AND ".join(parts), params


class MaxScalePostgresHistoryStore(_TracedStoreMixin, _CursorStore):
    _trace_role = "history"

    def __init__(self) -> None:
        self._ensured_schemas = set()

    def add_history(self, memory_id, old_memory, new_memory, event, **kwargs) -> None:
        record = {
            "memory_id": memory_id,
            "old_memory": old_memory,
            "new_memory": new_memory,
            "event": event,
            **kwargs,
        }
        self.batch_add_history([record])

    def batch_add_history(self, records) -> None:
        cursor = self._cursor()
        self._ensure_tables(cursor)
        for record in records:
            cursor.execute(
                """
                INSERT INTO memory_history
                    (id, memory_id, old_memory, new_memory, event, created_at, updated_at, is_deleted, actor_id, role)
                VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s, %s)
                """,
                (
                    str(uuid.uuid4()),
                    record.get("memory_id"),
                    record.get("old_memory"),
                    record.get("new_memory"),
                    record.get("event"),
                    record.get("created_at"),
                    record.get("updated_at"),
                    bool(record.get("is_deleted", False)),
                    record.get("actor_id"),
                    record.get("role"),
                ),
            )

    def get_history(self, memory_id):
        cursor = self._cursor()
        self._ensure_tables(cursor)
        cursor.execute(
            """
            SELECT id, memory_id, old_memory, new_memory, event, created_at, updated_at, is_deleted, actor_id, role
            FROM memory_history WHERE memory_id = %s ORDER BY created_at ASC, updated_at ASC
            """,
            (memory_id,),
        )
        return [
            {
                "id": row[0],
                "memory_id": row[1],
                "old_memory": row[2],
                "new_memory": row[3],
                "event": row[4],
                "created_at": row[5].isoformat() if hasattr(row[5], "isoformat") else row[5],
                "updated_at": row[6].isoformat() if hasattr(row[6], "isoformat") else row[6],
                "is_deleted": bool(row[7]),
                "actor_id": row[8],
                "role": row[9],
            }
            for row in cursor.fetchall()
        ]

    def save_messages(self, messages, session_scope) -> None:
        cursor = self._cursor()
        self._ensure_tables(cursor)
        now = datetime.now(timezone.utc).isoformat()
        for message in messages or []:
            cursor.execute(
                "INSERT INTO memory_messages (id, session_scope, role, content, name, created_at) VALUES (%s,%s,%s,%s,%s,%s)",
                (str(uuid.uuid4()), session_scope, message.get("role"), message.get("content"), message.get("name"), now),
            )

    def get_last_messages(self, session_scope, limit=10):
        cursor = self._cursor()
        self._ensure_tables(cursor)
        cursor.execute(
            """
            SELECT role, content, name, created_at FROM (
                SELECT role, content, name, created_at FROM memory_messages
                WHERE session_scope = %s ORDER BY created_at DESC LIMIT %s
            ) AS recent ORDER BY created_at ASC
            """,
            (session_scope, limit),
        )
        return [
            {
                "role": row[0],
                "content": row[1],
                "name": row[2],
                "created_at": row[3].isoformat() if hasattr(row[3], "isoformat") else row[3],
            }
            for row in cursor.fetchall()
        ]

    def reset(self) -> None:
        cursor = self._cursor()
        self._ensure_tables(cursor)
        cursor.execute("DELETE FROM memory_history")
        cursor.execute("DELETE FROM memory_messages")

    def close(self) -> None:
        pass

    def _ensure_tables(self, cursor) -> None:
        schema = _current_schema(cursor)
        if schema in self._ensured_schemas:
            return

        required = [
            "memory_history",
            "memory_messages",
            "memory_history_memory_id_idx",
            "memory_messages_scope_created_at_idx",
        ]
        missing = _missing_bootstrap_relations(cursor, required)
        if missing:
            joined = ", ".join(missing)
            raise _bootstrap_error(f"history objects in tenant schema '{schema}': {joined}")

        self._ensured_schemas.add(schema)


class MaxScalePostgresGraphStore(_TracedStoreMixin, _CursorStore):
    _trace_role = "graph"
    collection_name = "mem0_graph_relations"

    def __init__(self, connection: MaxScalePostgresConnection) -> None:
        self.connection = connection
        self._ensured_schemas = set()

    def touch(self, operation: str, scope: dict[str, Any] | None = None) -> None:
        cursor = self._cursor()
        scope = scope or {}
        cursor.execute(
            """
            SELECT %s AS operation, %s AS user_id, %s AS agent_id, %s AS run_id, current_schema()
            """,
            (
                operation,
                scope.get("user_id"),
                scope.get("agent_id"),
                scope.get("run_id"),
            ),
        )

    def add_from_results(self, add_result: Any, scope: dict[str, Any] | None = None) -> None:
        self._ensure_table()
        scope = scope or {}
        source = self._scope_source(scope)
        if not source:
            return

        for memory in self._memory_items(add_result):
            memory_id = str(memory.get("id") or "")
            memory_text = self._clean_memory(memory.get("memory"))
            if not memory_id or not memory_text:
                continue

            self._insert_relation(memory_id, source, "has_memory", memory_text, scope)
            for target in self._extract_targets(memory_text, source):
                self._insert_relation(memory_id, source, "mentions", target, scope)

    def search(self,
               query: str,
               scope: dict[str, Any] | None = None,
               memory_results: list[dict[str, Any]] | None = None,
               limit: int = 100) -> list[dict[str, str]]:
        self._ensure_table()
        scope = scope or {}
        where, params = self._scope_clause(scope)
        if not where:
            return []

        memory_ids = {
            str(item.get("id"))
            for item in memory_results or []
            if isinstance(item, dict) and item.get("id")
        }
        cursor = self._cursor()
        cursor.execute(
            f"""
            SELECT memory_id, source, relationship, target
            FROM {quote_ident(self.collection_name)}
            WHERE {where}
            ORDER BY created_at DESC
            LIMIT %s
            """,
            (*params, int(limit)),
        )

        rows = cursor.fetchall()
        rows.sort(key=lambda row: 0 if str(row[0]) in memory_ids else 1)
        query_terms = self._query_terms(query)
        relations = []
        seen = set()
        for _, source, relationship, target in rows:
            relation = {
                "source": str(source),
                "relationship": str(relationship),
                "target": str(target),
                "destination": str(target),
            }
            key = (relation["source"], relation["relationship"], relation["target"])
            if key in seen:
                continue
            if query_terms and len(relations) >= max(20, limit // 2) and not self._matches_query(relation, query_terms):
                continue
            seen.add(key)
            relations.append(relation)
            if len(relations) >= limit:
                break
        return relations

    def delete_scope(self, scope: dict[str, Any] | None = None) -> None:
        self._ensure_table()
        where, params = self._scope_clause(scope or {})
        if where:
            self._cursor().execute(f"DELETE FROM {quote_ident(self.collection_name)} WHERE {where}", params)

    def delete_memory(self, memory_id: str) -> None:
        self._ensure_table()
        self._cursor().execute(f"DELETE FROM {quote_ident(self.collection_name)} WHERE memory_id = %s", (memory_id,))

    def reset(self) -> None:
        self._ensure_table()
        self._cursor().execute(f"DELETE FROM {quote_ident(self.collection_name)}")

    def _ensure_table(self) -> None:
        cursor = self._cursor()
        schema = _current_schema(cursor)
        if schema in self._ensured_schemas:
            return

        missing = _missing_bootstrap_relations(cursor, [self.collection_name])
        if missing:
            raise _bootstrap_error(f"graph table '{self.collection_name}' in tenant schema '{schema}'")

        self._ensured_schemas.add(schema)

    def _insert_relation(self,
                         memory_id: str,
                         source: str,
                         relationship: str,
                         target: str,
                         scope: dict[str, Any]) -> None:
        target = target.strip()
        if not target:
            return

        self._cursor().execute(
            f"""
            INSERT INTO {quote_ident(self.collection_name)}
                (id, memory_id, source, relationship, target, user_id, agent_id, run_id, payload)
            VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s)
            ON CONFLICT (memory_id, source, relationship, target) DO NOTHING
            """,
            (
                str(uuid.uuid4()),
                memory_id,
                source,
                relationship,
                target[:500],
                scope.get("user_id"),
                scope.get("agent_id"),
                scope.get("run_id"),
                json_param({"source": "maxscale_mem0wrap"}),
            ),
        )

    def _scope_clause(self, scope: dict[str, Any]) -> tuple[str, list[str]]:
        parts = []
        params = []
        for key in ("user_id", "agent_id", "run_id"):
            if scope.get(key):
                parts.append(f"{key} = %s")
                params.append(str(scope[key]))
        return " AND ".join(parts), params

    def _scope_source(self, scope: dict[str, Any]) -> str | None:
        for key in ("user_id", "agent_id", "run_id"):
            if scope.get(key):
                return str(scope[key])
        return None

    def _memory_items(self, add_result: Any) -> list[dict[str, Any]]:
        if isinstance(add_result, dict):
            results = add_result.get("results")
            return results if isinstance(results, list) else []
        return add_result if isinstance(add_result, list) else []

    def _clean_memory(self, value: Any) -> str:
        if not isinstance(value, str):
            return ""
        lines = [line for line in value.splitlines() if not line.startswith("[Session timestamp:")]
        return " ".join(" ".join(lines).split())

    def _extract_targets(self, memory: str, source: str) -> list[str]:
        candidates = []
        for match in re.finditer(r"\b[A-Z][A-Za-z0-9_]*(?:[\s-]+[A-Z][A-Za-z0-9_]*){0,3}", memory):
            value = " ".join(match.group(0).split())
            if len(value) > 2 and value != source:
                candidates.append(value)
        return list(dict.fromkeys(candidates))[:8]

    def _query_terms(self, query: str) -> set[str]:
        return {term.lower() for term in re.findall(r"[A-Za-z][A-Za-z0-9_]{2,}", query or "")}

    def _matches_query(self, relation: dict[str, str], query_terms: set[str]) -> bool:
        haystack = " ".join(relation.values()).lower()
        return any(term in haystack for term in query_terms)
