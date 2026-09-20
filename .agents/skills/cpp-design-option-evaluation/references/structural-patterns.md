# Structural Patterns

Load this file when the design question is mainly about wrapping legacy code, bridging incompatible interfaces, layering responsibilities, preserving stable APIs, or separating abstraction from implementation.

## Adapter

- Use when a new feature must fit an old interface without rewriting the old side.
- Prefer for legacy backend APIs, protocol helpers, or external library wrappers.
- Reject when the mismatch is semantic, not just structural.

## Bridge

- Use when abstraction and implementation should evolve independently.
- Prefer when multiple front-side abstractions must share interchangeable back-side implementations.
- Reject when the extra layering does not buy real variation.

## Decorator

- Use when behavior should be added around an object without changing its base type.
- Prefer for tracing, caching, metrics, retries, or policy wrappers.
- Reject when wrapper order or ownership becomes hard to reason about.

## Facade

- Use when a subsystem is too detailed for its callers.
- Prefer for stabilizing a small public surface over a messy internal cluster.
- Reject when callers still need most of the hidden detail.

## Proxy

- Use when access control, lazy access, remote access, or instrumentation should look like the wrapped object.
- Prefer when caller code must stay unchanged.
- Reject when the proxy would hide meaningful latency or failure semantics.

## Composite

- Use when leaf and aggregate objects should be treated uniformly.
- Prefer for tree-like command plans or grouped filters.
- Reject when aggregation semantics differ too much from leaf semantics.

## Flyweight

- Use when many objects share immutable intrinsic state and memory pressure matters.
- Prefer only in hot-path or high-cardinality structures.
- Reject when sharing would complicate ownership or thread safety.

## Pimpl

- Use when compile-time isolation, ABI shielding, or private implementation churn matters.
- Prefer for stable public headers.
- Reject when the indirection cost and allocation overhead are not justified.
