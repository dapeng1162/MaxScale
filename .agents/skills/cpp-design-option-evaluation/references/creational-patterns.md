# Creational Patterns

Load this file when the design question is mainly about object creation, backend-specific construction, lifecycle setup, configuration-driven instantiation, or hiding concrete implementation types.

## Factory Method

- Use when subclasses or modules choose the concrete type to create.
- Prefer when creation varies by protocol, backend, or session subtype.
- Reject when construction logic is trivial and local.

## Abstract Factory

- Use when related families of objects must be created together with compatible variants.
- Prefer when router, session, parser, or backend helper objects must stay aligned.
- Reject when only one object type varies.

## Builder

- Use when construction has many ordered steps or optional parts that should stay readable.
- Prefer for complex config-derived assembly or test fixtures.
- Reject when the built object has only a few required parameters.

## Prototype

- Use when cloning a preconfigured object is cheaper or safer than reconstructing it.
- Prefer when preserving prepared state matters more than explicit construction.
- Reject when clone semantics would be subtle or ownership-heavy.

## Lazy Initialization

- Use when expensive resources should be created only on demand.
- Prefer when startup cost matters and failure can be handled later.
- Reject when first-use latency or race handling would become dangerous.

## Dependency Injection by interface / function object

- Use when collaborators should be replaceable for tests or deployment variants.
- Prefer for policies, clocks, allocators, dispatch hooks, or side-effectful dependencies.
- Reject when the injected surface is so small that a direct helper call is clearer.
