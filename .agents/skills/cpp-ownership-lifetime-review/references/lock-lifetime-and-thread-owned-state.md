# Lock Lifetime and Thread-Owned State

Load this file when lifetime review overlaps with locks, worker-owned objects, or asynchronous teardown.

## Review checks

- Is lock scope still bounded by RAII?
- Did the change let an object outlive the worker or thread that owns it?
- Are callbacks or deferred tasks still prevented from touching torn-down state?
- Did the code widen the lifetime of guarded state without updating the protection model?

## Red flags

- Manual unlock paths.
- Locks released only on success branches.
- Deferred work holding stale references into thread-owned or worker-owned state.
- Shared ownership obscuring who is allowed to destroy the object and when.
