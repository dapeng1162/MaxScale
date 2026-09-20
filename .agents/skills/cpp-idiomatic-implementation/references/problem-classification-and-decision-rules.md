# Problem Classification and Decision Rules

Load this file first when deciding what kind of C++ problem you are actually solving.

## Primary classifications

### resource_lifetime

- Use for owning resources, cleanup on all paths, locks, transactions, handles, and rollback semantics.
- Preferred idioms: RAII, scope guard, smart pointers, explicit non-copyable ownership.

### interface_boundary

- Use for plugin seams, mockable boundaries, implementation hiding, and stable headers.
- Preferred idioms: Interface Class, NVI, pImpl when justified, type erasure only when runtime heterogeneity truly needs a stable non-template surface.

### value_copy_move

- Use for value wrappers, copy or move policy, assignment safety, and polymorphic values.
- Preferred idioms: rule of zero, `noexcept` move when appropriate, copy-and-swap only when it materially improves clarity or safety, non-throwing swap when it helps assignment or container behavior.

### static_generic

- Use for compile-time variability, zero-overhead abstraction, traits, tag dispatch, policy customization, and generic algorithms.
- Preferred idioms: function objects, traits, tag dispatch, templates, CRTP only when it genuinely simplifies reuse or zero-overhead polymorphism.

### runtime_polymorphism

- Use for dynamic dispatch, runtime-selected behavior, stable hierarchies, and cloned polymorphic objects.
- Preferred idioms: explicit interface + virtual dispatch, strategy-style runtime polymorphism, type erasure as a secondary option.

### performance_layout

- Use for layout-sensitive wrappers, allocation-sensitive hot paths, code-size tradeoffs, and compile-firewall vs runtime-overhead tradeoffs.
- Preferred idioms: thin template, empty-base optimization, small-object optimization, fast pImpl only with a concrete case.

### concurrency_robustness

- Use for thread-safe facades, lock ownership, shared-state mediation, queue handoff, and synchronization-sensitive APIs.
- Preferred idioms: scoped locking, RAII lock ownership, thread-safe interface, explicit message passing when practical.

## Default decisions

- When the task is trivial, say `no special idiom` and keep the code simple.
- When exposing a mockable service boundary, default to Interface Class and add NVI only if invariants need enforcement.
- When behavior varies at runtime, default to explicit interface plus virtual dispatch before custom type erasure.
- When behavior varies at compile time, default to templates, function objects, traits, or tag dispatch before CRTP.
- When implementation churn should not leak into headers, consider pImpl, not fast pImpl by default.
- When someone proposes Singleton, reject it unless the ownership model truly leaves no cleaner option.

## Use with caution

- Fast pImpl
- Type erasure
- Small-object optimization
- Policy-based design
- SFINAE-heavy or TMP-heavy machinery that a simpler mechanism could replace

For any of the above, explain:

- why simpler alternatives are insufficient
- what debugging or maintenance cost is introduced
- what ABI, performance, or extensibility pressure justifies the choice

## Avoid by default

- raw owning pointers
- manual `new` / `delete` ownership protocols
- clever inheritance or TMP tricks that obscure intent
- custom type-erasure wrappers when ordinary interfaces or templates are enough

## Final self-check

- Did the idiom solve a real problem or just sound advanced?
- Is there a simpler language or standard-library solution?
- Is ownership obvious from the API?
- Will another C++ engineer understand it in one read?
- Did testability improve or get worse?
- Would the choice still stand if performance claims had to be measured?
