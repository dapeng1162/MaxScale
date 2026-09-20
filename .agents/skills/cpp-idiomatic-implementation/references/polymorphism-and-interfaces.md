# Polymorphism and Interfaces

Load this file when the change is about extension seams, behavior selection, plugin boundaries, or test injection.

## Prefer the simplest seam

- Use a concrete helper or free function when the variation is local and closed.
- Use runtime polymorphism when behavior varies at runtime and a stable interface boundary is valuable.
- Use static polymorphism or templates only when the variation is compile-time and performance or code generation really benefits.

## Interface rules

- Add interfaces at subsystem boundaries, test seams, or plugin seams. Avoid introducing them inside a tight local cluster unless multiple implementations are real.
- Keep the public surface minimal. Each added virtual or template-visible dependency is a long-term maintenance cost.
- Prefer passing collaborators explicitly over hidden global reachability.
- Prefer Interface Class style seams when the boundary is real.
- Use NVI when public invariants must be enforced before or after customization hooks.

## Test seam rules

- Prefer injecting a small interface or function object when tests need to control time, retries, backend answers, or dispatch.
- Do not widen production APIs solely to satisfy one narrow test if a local seam can solve it.

## Public boundary rules

- Treat `include/maxscale/` headers and module entrypoint-adjacent types as stability-sensitive.
- Avoid leaking implementation-only containers, private enums, or helper classes through public headers.

## Pattern hints

- Strategy fits runtime-selectable behavior.
- Templates or policy types fit compile-time-fixed behavior.
- Adapter fits legacy or mismatched interfaces.
- Decorator or proxy fits wrapper behavior when ownership and ordering stay clear.
- Type erasure is valid when a stable non-template surface must hide heterogeneous runtime behavior, but it is not the default first choice.

## Header and boundary notes

- If the choice affects public headers or plugin-facing stability, also pressure-test it with `cpp-api-abi-safe-refactor`.
- Use pImpl only when interface stability or compile-firewall value is real, not as reflexive encapsulation.

## MaxScale fit

- Router, filter, protocol, and module boundaries are already major interface seams.
- Prefer existing framework hooks over inventing a parallel abstraction layer.
