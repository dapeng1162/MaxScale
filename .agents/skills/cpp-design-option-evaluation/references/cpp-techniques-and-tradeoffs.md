# C++ Techniques and Tradeoffs

## Table of Contents

- Type erasure
- Variant + visitor
- CRTP / static polymorphism
- RAII guards
- Non-owning views
- Selection heuristics

Load this file when the option comparison is less about GoF patterns and more about C++-specific implementation mechanisms, ownership, test seams, or runtime-versus-compile-time tradeoffs.

## Type erasure

- Use when callers need a uniform runtime-polymorphic surface without exposing inheritance everywhere.
- Prefer when the variation set is open and compile-time coupling is too high.
- Reject when value semantics, allocation count, or debugging clarity are top priorities.

## Variant + visitor

- Use when the set of alternatives is closed and exhaustiveness matters.
- Prefer over inheritance for small closed unions with explicit handling logic.
- Reject when new variants will be added frequently by different modules.

## CRTP / static polymorphism

- Use when zero-cost abstraction matters and the hierarchy is stable.
- Prefer for hot-path helpers or policy mixins with simple contracts.
- Reject when readability, compile times, or binary size become a bigger risk.

## RAII guards

- Use when cleanup must be exception-safe and early-return-safe.
- Prefer for lock management, deferred rollback, and scoped state restoration.
- Reject only when object lifetime would outlive the intended scope boundary.

## Non-owning views

- Use `std::string_view`, spans, and references when ownership stays elsewhere and lifetime is explicit.
- Prefer in hot paths to avoid needless copies.
- Reject when the producer lifetime is unclear across async boundaries.

## Selection heuristics

- Compare runtime polymorphism versus compile-time polymorphism explicitly.
- Compare whether the variation set is open or closed.
- Compare whether extension happens by adding behaviors or adding data shapes.
- Compare lifecycle clarity, worker-affinity safety, and test seam quality before favoring elegance.
