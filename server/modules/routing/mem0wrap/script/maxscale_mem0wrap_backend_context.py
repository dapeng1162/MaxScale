from __future__ import annotations

from contextlib import contextmanager
from contextvars import ContextVar
from dataclasses import dataclass
from typing import Any, Iterator


@dataclass(frozen=True)
class EndpointContext:
    server_name: str
    address: str
    port: int
    database: str
    backend_user: str
    backend_password: str


@dataclass(frozen=True)
class TenantContext:
    shard_id: str
    schema: str
    role: str


@dataclass(frozen=True)
class ProviderContext:
    llm_base_url: str
    llm_api_key: str
    llm_model: str
    embedding_base_url: str
    embedding_api_key: str
    embedding_model: str
    embedding_dimensions: int
    enable_graph: bool


@dataclass(frozen=True)
class RequestContext:
    generation: int
    endpoint: EndpointContext
    tenant: TenantContext
    providers: ProviderContext


current_context: ContextVar[RequestContext | None] = ContextVar("current_mem0wrap_context", default=None)
current_cursor: ContextVar[Any | None] = ContextVar("current_mem0wrap_cursor", default=None)


def context_from_payload(payload: dict[str, Any]) -> RequestContext:
    endpoint = payload.get("endpoint") or {}
    tenant = payload.get("tenant") or {}
    providers = payload.get("providers") or {}
    return RequestContext(
        generation=int(payload.get("generation") or 0),
        endpoint=EndpointContext(
            server_name=str(endpoint.get("server_name") or ""),
            address=str(endpoint.get("address") or ""),
            port=int(endpoint.get("port") or 0),
            database=str(endpoint.get("database") or ""),
            backend_user=str(endpoint.get("backend_user") or ""),
            backend_password=str(endpoint.get("backend_password") or ""),
        ),
        tenant=TenantContext(
            shard_id=str(tenant.get("shard_id") or ""),
            schema=str(tenant.get("schema") or ""),
            role=str(tenant.get("role") or ""),
        ),
        providers=ProviderContext(
            llm_base_url=str(providers.get("llm_base_url") or ""),
            llm_api_key=str(providers.get("llm_api_key") or ""),
            llm_model=str(providers.get("llm_model") or ""),
            embedding_base_url=str(providers.get("embedding_base_url") or ""),
            embedding_api_key=str(providers.get("embedding_api_key") or ""),
            embedding_model=str(providers.get("embedding_model") or ""),
            embedding_dimensions=int(providers.get("embedding_dimensions") or 1536),
            enable_graph=bool(providers.get("enable_graph")),
        ),
    )


def endpoint_key(context: RequestContext) -> tuple[str, int, str, str]:
    endpoint = context.endpoint
    return (endpoint.address, endpoint.port, endpoint.database, endpoint.backend_user)


@contextmanager
def activate_context(context: RequestContext) -> Iterator[None]:
    token = current_context.set(context)
    try:
        yield
    finally:
        current_context.reset(token)
