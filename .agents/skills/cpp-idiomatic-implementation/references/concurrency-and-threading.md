# Concurrency and Threading

Load this file when the change affects synchronization, worker handoff, or shared state.

## Default guidance

- Prefer making ownership and synchronization boundaries explicit.
- Prefer narrow critical sections and deterministic locking structure.
- Prefer queue handoff or message passing over shared mutable state when practical.
- Avoid exposing partially synchronized APIs.

## Idiom hints

- Use scoped locking and RAII lock ownership for lock-based coordination.
- Use a thread-safe facade only when the abstraction truly owns synchronization responsibilities.
- Use shared state only when the consistency model is explicit and testable.

## MaxScale fit

- Worker-affinity is part of correctness, not a performance detail.
- Deferred callbacks, session teardown, and backend lifecycle often create concurrency bugs without obvious data races.
- Do not assume an object is safe to touch from another worker because the type itself looks lightweight.

## Mandatory test pressure

- State which race, ordering, cancellation, or teardown paths must be exercised before merge.
- If no concurrency impact exists, say so explicitly.
