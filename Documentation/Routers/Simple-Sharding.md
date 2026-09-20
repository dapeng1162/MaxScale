# Simple-Sharding

The **simple-sharding** router is a PostgreSQL router that binds each client
session to one backend server for the full lifetime of the session. It is meant
for deployments where an external control plane has already mapped tenants to
PostgreSQL shard databases.

The module status is currently **experimental**.

[TOC]

## Overview

`simple-sharding` uses the same topology format as `mem0wrap`. The PostgreSQL
login username is treated as the tenant id, and it must match the 16-character
suffix of one configured mem0wrap key hash.

When a client session starts, the router:

- finds the topology route whose key hash suffix matches the PostgreSQL user
- selects the shard server that is both `Running` and `Master`
- rejects the session if the shard has no running master or multiple running
  masters
- verifies that the PostgreSQL startup database exactly matches the shard
  `database`
- opens only the selected backend connection and routes every later client
  packet to that backend

The router does not create PostgreSQL users, databases, schemas or roles.
Tenant bootstrap is expected to be done before traffic reaches MaxScale.

## Configuration

Use `protocol=postgresprotocol` on the listener and a PostgreSQL monitor such as
`pgmon` for the backend servers.

```ini
[Shard-Monitor]
type=monitor
module=pgmon
servers=pg1,pg2
user=maxscale_monitor
password=maxscale_monitor_password
monitor_interval=500ms

[Shard1]
type=include
servers=pg1,pg2
database=tenant_shard1
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001

[Shard-Service]
type=service
router=simple-sharding
targets=pg1,pg2
topology=Shard1
user=maxscale_service_user
password=maxscale_service_password

[Shard-Listener]
type=listener
service=Shard-Service
protocol=postgresprotocol
port=5432

[pg1]
type=server
address=127.0.0.1
port=5433
protocol=postgres

[pg2]
type=server
address=127.0.0.1
port=5434
protocol=postgres
```

In this example, a PostgreSQL client must connect as user
`tenant0000000001` and request database `tenant_shard1`.

## Topology

`topology` has the same static include-section and runtime JSON forms as
`mem0wrap`.

Static configuration uses a comma-separated list of include sections:

```ini
[Shard1]
type=include
servers=pg1,pg2
database=tenant_shard1
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001

[Shard-Service]
type=service
router=simple-sharding
topology=Shard1
```

Runtime configuration uses the shard-centric JSON object:

```json
{
  "schema_version": 1,
  "generation": 12,
  "shards": {
    "shard1": {
      "database": "tenant_shard1",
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

Each server named in the selected shard must also be present in the service
`targets` list.
