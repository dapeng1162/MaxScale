# Special Members and Value Semantics

Load this file when deciding whether a type should be copyable, movable, defaulted, deleted, or manually managed.

## Rule of zero first

- If members already manage their own lifetime, default everything and let the compiler do the work.
- Avoid handwritten destructors, copy constructors, move constructors, or assignment operators unless a real resource contract requires them.
- If you define one lifecycle operation, re-check the whole lifecycle design instead of patching one function in isolation.

## When to delete operations

- Delete copy when the type represents unique ownership or a non-copyable runtime handle.
- Delete move only if object identity or external registration truly makes moving invalid.
- Keep copy and move support when the type is a plain value or configuration carrier.

## Construction rules

- Prefer constructors that fully establish invariants.
- Prefer factory helpers only when construction failure handling or ownership shape genuinely improves.
- Avoid multi-step setup if a single initialized state is possible.

## Move and exception rules

- Make move operations `noexcept` when the type benefits from container relocation and the invariant allows it.
- Do not handwrite moves that merely duplicate what member types already do.
- Use copy-and-swap only when it materially improves assignment clarity or exception safety.
- Prefer non-throwing `swap` when it helps container behavior or assignment structure.

## Polymorphic values

- Prefer ordinary values over polymorphic values unless the type must hide dynamic behavior behind value-like ownership.
- If a polymorphic value is needed, keep ownership obvious and copying semantics explicit.

## Common smells

- Manual cleanup flags that mirror member lifetimes.
- Custom copy or move code for types that only contain standard library members.
- Hidden aliasing between moved-from and moved-to objects.

## MaxScale fit

- Configuration structs, small helper objects, and parsed result containers should usually remain value-like.
- Session, endpoint, and worker-bound runtime objects are often intentionally non-copyable and sometimes non-movable. Make that explicit instead of accidental.
