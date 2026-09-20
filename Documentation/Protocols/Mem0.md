# Mem0 Protocol Module

The `mem0protocol` module implements the HTTPS client protocol used by the
`mem0wrap` router. It accepts mem0 platform-style HTTP requests, validates the
API key hash envelope and forwards structured request packets to the router.

The module status is currently **experimental**.

[TOC]

## Overview

`mem0protocol` is not a general-purpose HTTP listener. It is a dedicated
protocol module for the native-process mem0 wrapper path:

```text
MemoryClient or HTTPS client
  -> mem0protocol
  -> filters
  -> mem0wrap router
  -> Python mem0 worker
```

The protocol module is responsible for:

- HTTP/1.1 request parsing
- request body and header size limits
- mem0 API key hash syntax validation
- keep-alive connection API key consistency
- converting requests and responses to MaxScale internal packets

The protocol module is not responsible for:

- generating API keys
- calculating HMAC values
- looking up API keys in a catalog
- choosing a shard or PostgreSQL backend
- implementing mem0 business logic

Those responsibilities belong to the external control plane, `mem0wrap` router
configuration and the Python mem0 worker.

## HTTPS Requirement

`mem0protocol` requires TLS. A listener using `protocol=mem0protocol` must set
`ssl=true`, `ssl_key` and `ssl_cert`. If TLS is not enabled, the protocol module
will refuse to start.

Example:

```ini
[Mem0wrap-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port=8443
ssl=true
ssl_key=/etc/maxscale/mxs.key
ssl_cert=/etc/maxscale/mxs.crt
mem0protocol.max_body_size=16Mi
mem0protocol.max_header_size=64Ki
mem0protocol.api_key_hash_max_length=512
```

## API Key Header

Every request must contain an `Authorization` header using the `Token` scheme:

```text
Authorization: Token hmac-sha256:<64 lower hex chars>-<16 character database id>
```

The database id suffix may contain ASCII letters and digits. For example:

```text
Authorization: Token hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001
```

The protocol module validates only the format. It does not validate whether the
token exists or whether it is active. The `mem0wrap` router uses the token as a
topology lookup key.

The original `Authorization` header is removed from the forwarded request
headers. The validated API key hash is carried separately in the internal mem0
request envelope.

## Request Body Rules

`mem0protocol` validates body framing before a request reaches the router:

- `GET` and `DELETE` requests must not contain a body.
- `POST` and `PUT` requests may have an empty body.
- Non-empty `POST` and `PUT` bodies must be JSON objects.
- Requests larger than `mem0protocol.max_body_size` are rejected.
- Headers larger than `mem0protocol.max_header_size` are rejected.

HTTP pipelining is not supported. One frontend connection may have only one
in-flight request at a time.

## Keep-Alive Behavior

For keep-alive connections, the first accepted API key hash is remembered for
the lifetime of the connection. A later request on the same connection with a
different API key hash is rejected with `401` and the connection is closed.

This keeps response ordering and tenant routing unambiguous for the current
single in-flight implementation.

## Parameters

Protocol parameters are defined in listener sections with the scoped
`mem0protocol.` prefix.

### `max_body_size`

- **Type**: [size](../Getting-Started/Configuration-Guide.md#sizes)
- **Mandatory**: No
- **Dynamic**: No
- **Default**: `16Mi`

Maximum accepted mem0 HTTP request body size.

### `max_header_size`

- **Type**: [size](../Getting-Started/Configuration-Guide.md#sizes)
- **Mandatory**: No
- **Dynamic**: No
- **Default**: `64Ki`

Maximum accepted HTTP header section size.

### `api_key_hash_max_length`

- **Type**: [size](../Getting-Started/Configuration-Guide.md#sizes)
- **Mandatory**: No
- **Dynamic**: No
- **Default**: `512`

Maximum length of the API key hash token accepted in the `Authorization`
header.

### `api_key_max_length`

Alias for `api_key_hash_max_length`.

## Error Summary

Common protocol-level failures:

- Missing `Authorization` header: `401`
- Wrong authorization scheme: `401`
- Invalid API key hash format: `401`
- Body on `GET` or `DELETE`: `400`
- Non-object JSON body on `POST` or `PUT`: `400`
- A second request while one is already in flight: `409`

Router and worker failures are returned by the downstream `mem0wrap` router.

## Related Documents

- [Mem0wrap Router](../Routers/Mem0wrap.md)
- [Mem0wrap Native Process Tutorial](../Tutorials/Mem0wrap-Tutorial.md)
- [Mem0wrap REST API and Runtime Configuration](../REST-API/Mem0wrap.md)
