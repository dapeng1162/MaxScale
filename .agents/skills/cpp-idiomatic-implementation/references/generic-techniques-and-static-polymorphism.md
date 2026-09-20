# Generic Techniques and Static Polymorphism

Load this file when compile-time variation, generic helpers, or zero-overhead abstraction is the main pressure.

## Preferred order

- ordinary functions or local helpers
- function objects or lambdas
- traits or tag dispatch
- constrained templates
- CRTP only when it clearly helps reuse or zero-overhead polymorphism

## Rules

- Prefer the simplest generic mechanism that fits the repo’s language level and local style.
- Prefer named helpers over repeated complex lambdas or repeated TMP fragments.
- Avoid compile-time machinery that makes diagnostics, compile time, or debugging substantially worse without clear payoff.
- Prefer explicit template constraints when the local codebase already uses them cleanly.

## Pattern notes

- Traits fit type-dependent customization when the variation is stable and discoverable.
- Tag dispatch fits a small number of explicit compile-time branches.
- Function objects fit local policy injection without widening a class hierarchy.
- CRTP fits mixin-like reuse or compile-time polymorphism, not ordinary helper reuse by default.
- Type selection helpers are valid when they reduce duplication and stay readable.

## Smells

- SFINAE or TMP used to look sophisticated rather than to express a real constraint.
- Templates pushed into widely included headers without a real need.
- Compile-time specialization chosen when runtime polymorphism would be clearer and cheap enough.
