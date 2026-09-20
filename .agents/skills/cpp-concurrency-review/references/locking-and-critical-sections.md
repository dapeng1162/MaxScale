# Locking and Critical Sections

Load this file when the diff changes lock usage or guarded regions.

## Review checks

- Is lock scope still managed by RAII rather than manual `lock()` / `unlock()`?
- Did the change widen the critical section in a way that increases contention or deadlock risk?
- If multiple mutexes are involved, is acquisition ordering still safe and explicit?
- Did the diff move expensive or blocking work under a lock?

## Red flags

- Manual unlock paths.
- Lock scope widened around unrelated work.
- Multiple locks acquired without a clear safe pattern.
