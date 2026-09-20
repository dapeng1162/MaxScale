# Ownership and Lifetimes

Load this file when the change involves resource management, callback safety, packet or buffer lifetime, cleanup protocols, or ownership transfer.

## Core rules

- Prefer values when the object has a clear local owner and copy or move cost is acceptable.
- Treat raw pointers and references as non-owning observations.
- Use `std::unique_ptr` when ownership transfer is real and singular.
- Use `std::shared_ptr` only for explicit shared lifetime, not as a default escape hatch.
- Prefer RAII wrappers for cleanup, rollback, locks, and scoped state restoration.
- Prefer scope guards when a full wrapper type would be overkill but cleanup must still be structural.

## Borrowing rules

- Use references for required non-null borrowed objects.
- Use raw pointers for nullable non-owning relationships.
- Use `std::string_view`, spans, and iterators only when the producer lifetime is obviously long enough.
- Do not retain borrowed views across worker hops, deferred callbacks, or queued work unless lifetime is pinned elsewhere.

## Async and callback rules

- Make the cleanup owner obvious before scheduling deferred work.
- Do not capture `this` across deferred or cross-worker execution unless object lifetime is guaranteed.
- Prefer explicit state handles, endpoint references, or safe callback helpers over ad hoc captures.
- When session teardown can race with callbacks, design for cancellation or liveness checks first.

## Resource rules

- Keep resource ownership at the narrowest scope that can manage failure and cleanup.
- Avoid partially initialized objects whose cleanup rules depend on flags spread across the class.
- Prefer dedicated helper objects over manual paired `init`/`close` conventions when feasible.
- If a type owns a resource, make its non-copyability or ownership transfer rules explicit.

## MaxScale fit

- Worker-owned state must not silently move to another thread.
- Session and backend lifetimes are correctness boundaries, not implementation details.
- When handling `GWBUF` or backend handles, prefer explicit move or borrow semantics over hidden aliases.
