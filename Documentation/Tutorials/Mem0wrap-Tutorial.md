# Mem0wrap Native Process Tutorial

This tutorial shows a complete `mem0protocol` and `mem0wrap` configuration. It
creates a PostgreSQL shard, prepares one tenant, starts MaxScale and sends a
request with the Python mem0 `MemoryClient`.

The modules are currently **experimental**.

[TOC]

## Overview

The tutorial configures this path:

```text
MemoryClient
  -> HTTPS listener using mem0protocol
  -> mem0wrap router
  -> Python mem0 worker
  -> PostgreSQL tenant schema
```

The example uses one API key hash and one PostgreSQL shard. Additional API keys
can be added by adding their hashes to the shard topology or by updating the
`topology` parameter through the REST API.

## Prerequisites

You need:

- MaxScale built with PostgreSQL support
- PostgreSQL with the `vector` extension available
- a Python environment that can run the vendored mem0 worker dependencies
- OpenAI-compatible LLM and embedding endpoints
- TLS certificate and key for the `mem0protocol` listener

The examples use:

- MaxScale REST API: `127.0.0.1:8989`
- mem0wrap listener: `8443`
- PostgreSQL primary: `127.0.0.1:5432`
- PostgreSQL replica: `127.0.0.1:5433`
- shard database: `mem0_shard1`
- API key hash:

```text
hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001
```

The token suffix creates:

```text
tenant schema: user_tenant0000000001
tenant role:   mem0_tenant_tenant0000000001
```

## Step 1: Prepare PostgreSQL

Create the owner and broker roles. Use passwords and role attributes that match
your environment:

```sql
CREATE ROLE mem0_admin LOGIN PASSWORD 'mem0_admin_password';
CREATE ROLE mem0_broker LOGIN PASSWORD 'mem0_broker_password';
```

Create the shard database:

```sql
CREATE DATABASE mem0_shard1 OWNER mem0_admin;
```

Connect to `mem0_shard1` and prepare the extension schema, tenant role, tenant
schema and tables:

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

The worker validates these objects on first use and returns a bootstrap error if
one is missing. Request processing does not create or drop extensions, schemas,
tables or indexes; the tenant role only needs `USAGE` and table DML privileges,
not `CREATE` on the tenant schema.
```

The broker user configured in MaxScale as `backend_user` must be able to switch
to the tenant role.

## Step 2: Configure MaxScale

Create a MaxScale configuration like the following:

```ini
[maxscale]
threads=auto
admin_port=8989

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
backend_pool_max_backends_per_endpoint=50
backend_pool_max_backends=200
backend_pool_idle_timeout=300s
backend_request_timeout=120s

[Mem0wrap-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port=8443
ssl=true
ssl_key=/etc/maxscale/mxs.key
ssl_cert=/etc/maxscale/mxs.crt
ssl_version=TLSv1.2,TLSv1.3
mem0protocol.max_body_size=16Mi
mem0protocol.max_header_size=64Ki
mem0protocol.api_key_hash_max_length=512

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

The shard include section maps API key hash tokens to a physical PostgreSQL
database and server candidate set. The router uses the monitor state to choose
the unique running master from the shard.

## Step 3: Start MaxScale

Start MaxScale normally:

```bash
maxscale --config=/etc/maxscale.cnf
```

Check that the service has started and that `pg1` or `pg2` is the running
master:

```bash
maxctrl list services
maxctrl list servers
```

Inspect `mem0wrap` diagnostics:

```bash
maxctrl api get services/Mem0wrap-Service data.attributes.router_diagnostics
```

Expected shape:

```json
{
  "mode": "native_process",
  "topology_generation": 0,
  "shards": 1,
  "backend_pool": {
    "worker_running": true,
    "pending_submits": 0,
    "active_requests": 0,
    "total_backends": 0,
    "idle_backends": 0
  }
}
```

`total_backends` may remain `0` until the first request starts a Python worker.

Inspect the parsed topology mapping:

```bash
maxctrl show service Mem0wrap-Service topology
```

The first table lists shard servers and the current routable master. The second
table lists API key hash to tenant mappings. The original API key is not stored
or displayed.

## Step 4: Send a Request

The Python mem0 client can connect through MaxScale:

```python
import httpx
from mem0 import MemoryClient

api_key = (
    "hmac-sha256:"
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    "-tenant0000000001"
)

client = MemoryClient(
    api_key=api_key,
    host="https://127.0.0.1:8443",
    client=httpx.Client(verify="/etc/maxscale/mxs.crt", timeout=300),
)

result = client.add(
    "Remember I like pizza",
    user_id="alice",
    infer=False,
    metadata={"source": "tutorial"},
)

print(result)
```

For a quick manual check with `curl`:

```bash
curl -k \
  -H "Authorization: Token hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001" \
  -H "Content-Type: application/json" \
  https://127.0.0.1:8443/v1/memories/ \
  -d '{
    "messages": [
      {"role": "user", "content": "Remember I like pizza"}
    ],
    "user_id": "alice",
    "metadata": {"source": "tutorial"},
    "infer": false
  }'
```

## Step 5: Verify PostgreSQL Storage

The row is stored in the tenant schema selected by the API key suffix:

```sql
SELECT payload
FROM "user_tenant0000000001".memories;
```

History rows are stored in the same tenant schema:

```sql
SELECT event, new_memory
FROM "user_tenant0000000001".memory_history
ORDER BY created_at;
```

## Step 6: Update Runtime Topology

Topology can be updated through the REST API with a service PATCH request:

```json
{
  "data": {
    "attributes": {
      "parameters": {
        "topology": {
          "schema_version": 1,
          "generation": 2,
          "shards": {
            "shard1": {
              "database": "mem0_shard1",
              "servers": {
                "pg1": {},
                "pg2": {}
              },
              "key_hashes": [
                "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001",
                "hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-tenant0000000002"
              ]
            }
          }
        }
      }
    }
  }
}
```

Apply it:

```bash
curl -u admin:mariadb \
  -X PATCH \
  -H "Content-Type: application/json" \
  -d @mem0wrap-topology.json \
  http://127.0.0.1:8989/v1/services/Mem0wrap-Service
```

Before sending traffic with the new key, create the matching tenant schema and
role. MaxScale does not currently create tenant storage objects.

## Complete Example Summary

The minimum moving parts are:

- `mem0protocol` listener with TLS enabled
- `mem0wrap` service with provider and backend worker parameters
- shard include section or runtime topology JSON
- PostgreSQL monitor for master state
- tenant role and schema derived from each API key hash suffix
- pre-created tenant tables
- client requests using `Authorization: Token <api_key_hash>`

For detailed parameter descriptions, see:

- [Mem0 Protocol Module](../Protocols/Mem0.md)
- [Mem0wrap Router](../Routers/Mem0wrap.md)
- [Mem0wrap REST API and Runtime Configuration](../REST-API/Mem0wrap.md)
