# Behavioral Patterns

## Table of Contents

- Strategy
- Template Method
- Template Policy
- State
- Command
- Observer / pub-sub
- Chain of Responsibility
- Mediator
- Visitor

Load this file when the design question is mainly about behavior selection, state transitions, request processing flow, event delivery, or callback orchestration.

## Strategy

- Use when runtime behavior must be selected per object, per route, or per request.
- Prefer over inheritance-heavy branching when MaxScale already has stable object boundaries.
- Reject when behavior is fixed at compile time and the indirection cost is unjustified.

## Template Method

- Use when the outer algorithm is stable but a few ordered steps vary.
- Prefer when existing base classes already define lifecycle skeletons.
- Reject when variation points are cross-cutting or optional rather than strictly ordered.

## Template Policy

- Use when behavior must be selected at compile time for performance or binary-shape reasons.
- Prefer over Strategy only when the variation set is stable and code-size growth is acceptable.
- Reject when runtime configurability, ABI stability, or test seam injection matters more.

## State

- Use when an object has explicit phases with different legal transitions and actions.
- Prefer when state transitions need to become visible instead of being spread across booleans.
- Reject when the object has only one or two simple branches.

## Command

- Use when requests need queueing, replay, cancellation, batching, or deferred execution.
- Prefer when a worker boundary or async dispatch already exists.
- Reject when a plain function call is sufficient and command objects would only add ceremony.

## Observer / pub-sub

- Use when one producer notifies multiple consumers with weak coupling.
- Prefer when listeners are optional or when extension points must not know concrete receivers.
- Reject when ordering, backpressure, or lifecycle ownership would become ambiguous.

## Chain of Responsibility

- Use when handlers should get a chance to accept, transform, or reject a request in sequence.
- Prefer for validation pipelines, routing decisions, or fallback logic.
- Reject when the chosen path must be explicit and easy to trace.

## Mediator

- Use when many peers currently know too much about each other.
- Prefer when coordination logic is centralized and stateful.
- Reject when the mediator would become a new god object.

## Visitor

- Use when the object structure is stable but new operations are added frequently.
- Prefer for AST-like or command-tree traversal, not for volatile domain models.
- Reject when adding new node types is more common than adding new operations.
