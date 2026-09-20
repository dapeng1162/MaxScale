# Mem0wrap REST API and Runtime Configuration

This document describes how `mem0wrap` is represented in the MaxScale REST API.
`mem0wrap` is managed through the standard service resource and adds a
generic module-command topology inspection resource.

[TOC]

## Service Resource

A `mem0wrap` service is returned by the normal service endpoint:

```text
GET /v1/services/Mem0wrap-Service
```

The service response contains the normal service attributes plus
`router_diagnostics`.

Example diagnostic payload:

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

`backend_cancellations` counts active worker requests cancelled by MaxScale,
including frontend close handling. `backend_health_failures` counts idle workers
removed before reuse because their process or IPC channel was no longer healthy.

With MaxCtrl:

```bash
maxctrl api get services/Mem0wrap-Service data.attributes.router_diagnostics
```

## Topology Mapping Resource

The current parsed topology mapping can be inspected with:

```text
GET /v1/maxscale/modules/mem0wrap/topology?Mem0wrap-Service
```

This resource reports the currently configured `TopologySnapshot`; it does not
reparse the original configuration text and it is not included in the default
`router_diagnostics` payload.

The response stores the mapping in the JSON API `meta` field:

```json
{
  "meta": {
    "configured": true,
    "schema_version": 1,
    "generation": 12,
    "shards": [
      {
        "id": "shard1",
        "database": "mem0_shard1",
        "routing_status": "ok",
        "current_master": "pg1",
        "servers": [
          {
            "name": "pg1",
            "address": "127.0.0.1",
            "port": 5432,
            "state": "Master, Running",
            "current_master": true
          },
          {
            "name": "pg2",
            "address": "127.0.0.1",
            "port": 5433,
            "state": "Slave, Running",
            "current_master": false
          }
        ],
        "routes": [
          {
            "api_key_hash": "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001",
            "tenant_schema": "user_tenant0000000001",
            "tenant_role": "mem0_tenant_tenant0000000001"
          }
        ]
      }
    ]
  }
}
```

`routes[]` contains only configured API key hashes, never the original API keys.

`routing_status` is one of:

- `ok`: exactly one running master is available for the shard
- `no_running_master`: no shard server is both `Running` and `Master`
- `multiple_running_masters`: more than one shard server is both `Running` and `Master`

If the topology is not configured, the endpoint returns `200 OK` with:

```json
{
  "meta": {
    "configured": false,
    "schema_version": 1,
    "generation": 0,
    "shards": []
  }
}
```

If the service exists but does not use the `mem0wrap` router, the endpoint
returns a JSON API error with status `400 Bad Request`. Missing services return
`404 Not Found`.

With MaxCtrl:

```bash
maxctrl show service Mem0wrap-Service topology
```

## Runtime Parameters

The `mem0wrap` router supports runtime configuration. Use the standard service
PATCH endpoint:

```text
PATCH /v1/services/Mem0wrap-Service
```

Only parameters marked dynamic in the router documentation can be updated this
way. See [Mem0wrap](../Routers/Mem0wrap.md) for the complete parameter list.

## Updating Backend Pool Limits

The backend pool limit parameters are dynamic:

- `backend_pool_max_backends_per_endpoint`
- `backend_pool_max_backends`
- `backend_pool_idle_timeout`
- `backend_request_timeout`

`backend_pool_max_queue` is still accepted for legacy configurations, but it is
ignored because `mem0wrap` does not queue backend pool requests.

Example request:

```json
{
  "data": {
    "attributes": {
      "parameters": {
        "backend_pool_max_backends_per_endpoint": 50,
        "backend_pool_max_backends": 200,
        "backend_pool_idle_timeout": "120s",
        "backend_request_timeout": "120s"
      }
    }
  }
}
```

Example with `curl`:

```bash
curl -u admin:mariadb \
  -X PATCH \
  -H "Content-Type: application/json" \
  -d @pool-limits.json \
  http://127.0.0.1:8989/v1/services/Mem0wrap-Service
```

## Updating Topology

The `topology` parameter is dynamic. Static configuration may use include
sections, but REST API updates must use the JSON topology object.

Example request body:

```json
{
  "data": {
    "attributes": {
      "parameters": {
        "topology": {
          "schema_version": 1,
          "generation": 13,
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
            },
            "shard2": {
              "database": "mem0_shard2",
              "servers": {
                "pg3": {}
              },
              "key_hashes": [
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

The topology update is validated before it is accepted. Validation checks
include:

- `schema_version` is `1`
- every shard has a non-empty `database`
- every shard has a non-empty `servers` object
- server names refer to existing MaxScale server objects
- every shard has a non-empty `key_hashes` array
- every key hash has the required `hmac-sha256:<64 lower hex>-<16 id chars>` shape
- key hashes are unique across the topology
- no unknown fields are present

If validation fails, MaxScale rejects the PATCH request and the previous
configuration remains active.

## Current Module Commands

`mem0wrap` exposes the passive module command `topology <service>`. The REST
topology view is exposed through that generic module command resource.

The design-level `reload-catalog` command is not implemented in the current
code.

Topology changes are applied through the service `topology` parameter. API key
generation, HMAC calculation, key activation state and tenant bootstrap remain
outside MaxScale in the current implementation.

## Complete Runtime Configuration Example

The following example updates both topology and backend pool limits:

```json
{
  "data": {
    "attributes": {
      "parameters": {
        "topology": {
          "schema_version": 1,
          "generation": 20,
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
        },
        "backend_pool_max_backends_per_endpoint": 50,
        "backend_pool_max_backends": 200,
        "backend_pool_idle_timeout": "300s",
        "backend_request_timeout": "120s"
      }
    }
  }
}
```

Apply it with:

```bash
curl -u admin:mariadb \
  -X PATCH \
  -H "Content-Type: application/json" \
  -d @mem0wrap-runtime.json \
  http://127.0.0.1:8989/v1/services/Mem0wrap-Service
```

## Related Documents

- [Service Resource](Resources-Service.md)
- [MaxScale REST API](API.md)
- [Mem0wrap Router](../Routers/Mem0wrap.md)
- [Mem0 Protocol Module](../Protocols/Mem0.md)
- [Mem0wrap Native Process Tutorial](../Tutorials/Mem0wrap-Tutorial.md)
