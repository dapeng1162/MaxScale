# Mem0wrap

The **mem0wrap** router exposes a mem0-compatible HTTPS API by running the
vendored Python mem0 core in MaxScale-managed worker processes. The router
handles topology lookup, tenant context construction and Python worker
lifecycle. The Python worker performs the mem0 workflow and connects directly
to PostgreSQL.

The module status is currently **experimental**.

[TOC]

## Overview

`mem0wrap` is the native-process mem0 router. It keeps MaxScale in the request
path while avoiding a full C++ reimplementation of the mem0 Python business
logic.

The request path is:

```text
MemoryClient
  -> mem0protocol listener
  -> mem0wrap router
  -> BackendPool
  -> Python mem0 worker
  -> PostgreSQL
```

The router currently:

- accepts only the `mem0protocol` client protocol
- maps API key hash tokens to shard topology entries
- derives the tenant schema and role from the API key hash suffix
- selects the current unique running master from a shard server set
- starts and reuses Python worker backend processes through a service-level pool
- forwards provider configuration to the Python worker

The router does not currently:

- generate API keys
- store original `sk-*` keys
- calculate HMAC values
- create tenant schemas, roles or tables
- load a separate API key catalog
- implement a `reload-catalog` module command

API key creation, shard assignment and tenant bootstrap are expected to be done
by an external control plane or a test bootstrap script.

## Deployment Model

### Protocol

Use `protocol=mem0protocol` on the listener. `mem0protocol` requires TLS.

See [Mem0 Protocol Module](../Protocols/Mem0.md) for protocol-level
configuration.

### PostgreSQL Backends

The servers listed in a shard topology are PostgreSQL servers. A PostgreSQL
monitor such as `pgmon` is recommended because `mem0wrap` selects the unique
server that is both `Running` and `Master`.

If a shard has no running master, or more than one running master, requests for
that shard fail with `503`.

### Tenant Storage

The Python worker connects directly to the selected PostgreSQL server and
database. For each API key hash, `mem0wrap` derives:

```text
tenant_schema=user_<database_id>
tenant_role=mem0_tenant_<database_id>
```

For example, the key:

```text
hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001
```

uses:

```text
tenant_schema=user_tenant0000000001
tenant_role=mem0_tenant_tenant0000000001
```

The worker sets the role and search path inside each request transaction:

```sql
SET LOCAL ROLE "mem0_tenant_tenant0000000001";
SELECT set_config('search_path', '"user_tenant0000000001", extensions', true);
```

Tenant schemas and roles must exist before traffic is sent to MaxScale.

## Basic Configuration

```ini
[Mem0wrap-Monitor]
type=monitor
module=pgmon
servers=pg1,pg2
user=test
password=test
monitor_interval=500ms

[Mem0wrap-Shard1]
type=include
servers=pg1,pg2
database=mem0_shard1
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001

[Mem0wrap-Service]
type=service
router=mem0wrap
topology=Mem0wrap-Shard1
user=maxscale_service_user
password=maxscale_service_password
backend_user=mem0_broker
backend_password=mem0_broker_password
worker_python=python3
llm_base_url=https://provider.example.com/v1
llm_api_key=provider-key
llm_model=chat-model
embedding_base_url=https://provider.example.com/v1
embedding_api_key=provider-key
embedding_model=embedding-model
embedding_dimensions=1536

[Mem0wrap-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port=8443
ssl=true
ssl_key=/etc/maxscale/mxs.key
ssl_cert=/etc/maxscale/mxs.crt

[pg1]
type=server
address=127.0.0.1
port=5432
protocol=postgres

[pg2]
type=server
address=127.0.0.1
port=5433
protocol=postgres
```

## Topology

`topology` is a shard-centric mapping from API key hash tokens to PostgreSQL
server sets and physical databases.

### Static Include Sections

In static configuration, `topology` is a comma-separated list of include
sections:

```ini
[Shard1]
type=include
servers=pg1,pg2
database=mem0_shard1
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001,hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-tenant0000000002

[Mem0wrap-Service]
type=service
router=mem0wrap
topology=Shard1
```

Each include section must contain:

- `type=include`
- `servers`: one or more server names
- `database`: physical PostgreSQL database used by the shard
- `key_hashes`: comma-separated API key hash tokens

Duplicate key hashes and unknown servers are rejected.

### Runtime JSON Form

For REST API updates, the topology is a JSON object:

```json
{
  "schema_version": 1,
  "generation": 12,
  "shards": {
    "shard1": {
      "database": "mem0_shard1",
      "servers": {
        "pg1": {},
        "pg2": {}
      },
      "key_hashes": [
        "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001"
      ]
    }
  }
}
```

`schema_version` must be `1`. `generation` is carried to the worker context and
is useful for diagnostics. Server objects must be empty objects in the current
implementation.

### Topology Mapping View

The current parsed topology can be inspected without reading the PATCH input
format from the service parameters:

```bash
maxctrl show service Mem0wrap-Service topology
```

The same data is available through the REST API:

```text
GET /v1/maxscale/modules/mem0wrap/topology?Mem0wrap-Service
```

The view reports:

- `configured`, `schema_version` and `generation`
- one entry per shard with `id`, `database`, `routing_status` and `current_master`
- `servers[]` with `name`, `address`, `port`, `state` and `current_master`
- `routes[]` with `api_key_hash`, `tenant_schema` and `tenant_role`

Only configured API key hashes are shown. Original API keys are never stored or
reported by `mem0wrap`.

`routing_status` can be:

- `ok`
- `no_running_master`
- `multiple_running_masters`

## Routing Behavior

For each request:

1. `mem0protocol` validates the API key hash format.
2. `mem0wrap` looks up the hash in `topology`.
3. The matching shard defines the physical database and server candidates.
4. The token suffix defines tenant schema and role.
5. The router selects the unique running master in the shard.
6. The request is submitted to the `BackendPool`.
7. The Python worker receives `SET_CONTEXT`, then `CLIENT_REQUEST`.

Unknown API key hashes return `401`. Missing topology, invalid topology, no
running master and multiple running masters return `503`.

## Backend Pool

The router owns a service-level backend pool. The pool runs on a dedicated
MaxScale worker thread and manages Python worker backend slots.

Current behavior:

- idle workers are reused by endpoint `address:port`
- each request sends a fresh `SET_CONTEXT`
- new workers are created up to the configured limits
- requests fail immediately when all matching workers are busy and no new worker can be created
- failed workers are removed after the active request completes
- idle workers are recycled after `backend_pool_idle_timeout`
- idle workers that fail the passive process/channel health check are removed before reuse
- active worker requests are failed after `backend_request_timeout`
- active worker requests are cancelled when the frontend session closes

Pool diagnostics are visible through the service REST resource in
`router_diagnostics.backend_pool`. Timeout and cancel paths mark the worker slot
failed, terminate the Python worker process and create a fresh worker for later
requests.

## Supported mem0 Routes

The Python worker currently handles these mem0-compatible routes:

- `GET /v1/ping/`
- `POST /v1/memories/`
- `POST /v3/memories/add/`
- `GET /v1/memories/`
- `GET /v3/memories/`
- `POST /v3/memories/`
- `POST /v1/memories/search/`
- `POST /v2/memories/search/`
- `POST /v3/memories/search/`
- `POST /v1/search/`
- `POST /search/`
- `GET /v1/memories/{memory_id}/`
- `PUT /v1/memories/{memory_id}/`
- `DELETE /v1/memories/{memory_id}/`
- `DELETE /v1/memories/`
- `GET /v1/memories/{memory_id}/history/`
- `GET /v3/memories/{memory_id}/history/`
- `GET /v1/entities/`
- `DELETE /v2/entities/{type}/{name}/`
- `POST /v1/memories/reset/`
- `POST /v1/reset/`
- `POST /reset/`

The worker maps these routes to Python mem0 core calls. Platform APIs outside
the memory CRUD/search/history/reset path are not currently implemented.

## Tenant Bootstrap Example

The exact schema can be managed by an external control plane. The current
worker storage adapter expects a tenant schema with the following tables:

The example assumes that `mem0_admin` owns the shard database and that
`mem0_broker` is the PostgreSQL login role configured as `backend_user`.

```sql
CREATE SCHEMA IF NOT EXISTS extensions;
CREATE EXTENSION IF NOT EXISTS vector WITH SCHEMA extensions;

CREATE ROLE "mem0_tenant_tenant0000000001" NOLOGIN;
CREATE SCHEMA "user_tenant0000000001" AUTHORIZATION mem0_admin;

CREATE TABLE "user_tenant0000000001".memories (
    id      UUID PRIMARY KEY,
    vector  extensions.vector(1536),
    payload JSONB NOT NULL
);

CREATE TABLE "user_tenant0000000001".memory_history (
    id         TEXT PRIMARY KEY,
    memory_id  TEXT NOT NULL,
    old_memory TEXT,
    new_memory TEXT,
    event      TEXT NOT NULL,
    created_at TIMESTAMPTZ,
    updated_at TIMESTAMPTZ,
    is_deleted BOOLEAN DEFAULT false,
    actor_id   TEXT,
    role       TEXT
);

CREATE TABLE "user_tenant0000000001".memory_messages (
    id            TEXT PRIMARY KEY,
    session_scope TEXT,
    role          TEXT,
    content       TEXT,
    name          TEXT,
    created_at    TIMESTAMPTZ
);

CREATE INDEX memory_history_memory_id_idx
    ON "user_tenant0000000001".memory_history(memory_id, created_at, updated_at);

CREATE INDEX memory_messages_scope_created_at_idx
    ON "user_tenant0000000001".memory_messages(session_scope, created_at DESC);

CREATE TABLE "user_tenant0000000001".mem0_graph_relations (
    id           UUID PRIMARY KEY,
    memory_id    TEXT NOT NULL,
    source       TEXT NOT NULL,
    relationship TEXT NOT NULL,
    target       TEXT NOT NULL,
    user_id      TEXT,
    agent_id     TEXT,
    run_id       TEXT,
    payload      JSONB,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    UNIQUE(memory_id, source, relationship, target)
);

GRANT USAGE ON SCHEMA extensions TO "mem0_tenant_tenant0000000001";
GRANT USAGE ON SCHEMA "user_tenant0000000001" TO "mem0_tenant_tenant0000000001";
GRANT SELECT, INSERT, UPDATE, DELETE
    ON ALL TABLES IN SCHEMA "user_tenant0000000001"
    TO "mem0_tenant_tenant0000000001";
GRANT "mem0_tenant_tenant0000000001" TO mem0_broker;
```

The worker validates these objects on first use and returns a bootstrap error if
one is missing. Request processing does not create or drop extensions, schemas,
tables or indexes; the tenant role only needs `USAGE` and table DML privileges,
not `CREATE` on the tenant schema.

Use the same vector dimension as `embedding_dimensions`.

## Parameters

### `topology`

- **Type**: object
- **Mandatory**: No
- **Dynamic**: Yes
- **Default**: empty

Shard topology. Static configuration may use a comma-separated include-section
list. Runtime configuration uses the JSON object form described above.

### `backend_user`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

PostgreSQL broker user used by Python worker connections.

### `backend_password`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

PostgreSQL broker password used by Python worker connections.

### `worker_python`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: `python3`

Python executable used to start the mem0 worker.

### `worker_script`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

Path to the mem0wrap worker script. If empty, MaxScale first uses the built-in
default path when available and otherwise falls back to the installed
`maxscale-mem0wrap-worker` script in the MaxScale binary directory.

### `mem0_source_dir`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

Path to the extracted vendored mem0 Python source. If empty, MaxScale first
uses the build-tree vendored source when available and otherwise falls back to
the installed `share/maxscale/mem0wrap/mem0-2.0.1` directory.

### `llm_base_url`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

OpenAI-compatible base URL for LLM requests made by the Python mem0 worker.

### `llm_api_key`

- **Type**: password
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

API key for LLM requests.

### `llm_model`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

Model id for LLM requests.

### `embedding_base_url`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

OpenAI-compatible base URL for embedding requests made by the Python mem0
worker.

### `embedding_api_key`

- **Type**: password
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

API key for embedding requests.

### `embedding_model`

- **Type**: string
- **Mandatory**: No
- **Dynamic**: No
- **Default**: empty

Model id for embedding requests.

### `embedding_dimensions`

- **Type**: integer
- **Mandatory**: No
- **Dynamic**: No
- **Default**: `1536`

Embedding vector dimension used by worker storage configuration. This must
match the tenant table vector dimension.

### `backend_pool_max_queue`

- **Type**: integer
- **Mandatory**: No
- **Dynamic**: Yes
- **Default**: `128`

Deprecated and ignored. `mem0wrap` no longer queues backend pool requests; if no
idle backend is available and the pool cannot create another backend within
`backend_pool_max_backends_per_endpoint` and `backend_pool_max_backends`, the
request fails immediately.

### `backend_pool_max_backends_per_endpoint`

- **Type**: integer
- **Mandatory**: No
- **Dynamic**: Yes
- **Default**: `50`

Maximum cached Python worker backends per endpoint address and port.

### `backend_pool_max_backends`

- **Type**: integer
- **Mandatory**: No
- **Dynamic**: Yes
- **Default**: `200`

Maximum total cached Python worker backends for the service.

### `backend_pool_idle_timeout`

- **Type**: [duration](../Getting-Started/Configuration-Guide.md#durations)
- **Mandatory**: No
- **Dynamic**: Yes
- **Default**: `300s`

How long an idle worker backend is kept in the service pool. `0s` disables idle
caching after each request completes.

### `backend_request_timeout`

- **Type**: [duration](../Getting-Started/Configuration-Guide.md#durations)
- **Mandatory**: No
- **Dynamic**: Yes
- **Default**: `120s`

Maximum time an active Python worker request may run. When the timeout expires,
MaxScale returns a backend timeout response, marks that worker failed and starts
a fresh worker for later requests. `0s` disables request timeout.

## Diagnostics

`GET /v1/services/<service-name>` includes `router_diagnostics`:

```json
{
  "mode": "native_process",
  "topology_generation": 12,
  "shards": 1,
  "backend_pool": {
    "worker_running": true,
    "worker_id": 3,
    "pending_submits": 0,
    "active_requests": 0,
    "total_backends": 1,
    "idle_backends": 1,
    "max_backends_per_endpoint": 50,
    "max_backends": 200,
    "idle_timeout_seconds": 300,
    "request_timeout_seconds": 120,
    "backend_starts": 1,
    "backend_failures": 0,
    "backend_recycles": 0,
    "backend_cancellations": 0,
    "backend_health_failures": 0,
    "pending_submit_rejects": 0
  },
  "request_stats": {
    "total": {
      "requests": 3,
      "successes": 2,
      "failures": 1,
      "total_duration_ms": 21,
      "avg_duration_ms": 7.0,
      "min_duration_ms": 1,
      "max_duration_ms": 15
    },
    "dimensions": [
      {
        "api_type": "add",
        "tenant": "user_ab12cd34ef56gh78",
        "shard_id": "shard1",
        "requests": 1,
        "successes": 1,
        "failures": 0,
        "total_duration_ms": 8,
        "avg_duration_ms": 8.0,
        "min_duration_ms": 8,
        "max_duration_ms": 8
      }
    ]
  }
}
```

`request_stats` groups completed mem0wrap router requests by `api_type`,
`tenant` and `shard_id`. Requests rejected by the `mem0protocol` parser before
they reach the router are not included. Unknown routes or dimensions are reported
as `unknown`.

## Related Documents

- [Mem0 Protocol Module](../Protocols/Mem0.md)
- [Mem0wrap REST API and Runtime Configuration](../REST-API/Mem0wrap.md)
- [Mem0wrap Native Process Tutorial](../Tutorials/Mem0wrap-Tutorial.md)
