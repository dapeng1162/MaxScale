# MaxScale Fit Checklist

Load this file when comparing options for MaxScale runtime code, especially routers, protocol handlers, sessions, monitors, or worker-owned objects.

## Required checks

- Check whether the option preserves worker affinity and avoids hidden cross-thread ownership.
- Check whether late callbacks, cancellations, and session teardown still have one obvious cleanup owner.
- Check whether backend state transitions stay explicit.
- Check whether startup and runtime failure paths stay observable and recoverable.
- Check whether the option matches nearby MaxScale patterns before introducing a new abstraction.

## Prefer these directions

- Prefer small seams over subsystem-wide rewrites.
- Prefer explicit lifecycle controllers over dispersed boolean state.
- Prefer wrappers or adapters when integrating legacy code that is risky to reshape.
- Prefer compile-time techniques only when the variation set is stable and the performance case is real.
- Prefer runtime-injectable seams when tests need to control clocks, dispatch, retries, or backend responses.

## Red flags

- Hidden ownership transfer across worker boundaries.
- Wrapper stacks that obscure timeout, retry, or logging order.
- Factories that allocate families of objects without a clear destruction owner.
- Observer-like fan-out without unsubscribe discipline.
- Template-heavy designs that force broad recompilation for minor policy changes.
- New abstractions that require touching code previously identified as `哪里最不该动`.
