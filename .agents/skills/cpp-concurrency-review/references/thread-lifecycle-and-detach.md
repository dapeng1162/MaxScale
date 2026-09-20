# Thread Lifecycle and Detach

Load this file when the diff touches thread creation, async worker ownership, or shutdown.

## Review checks

- Did the change detach a thread or make thread ownership harder to reason about?
- Does shutdown still wait for or cancel the right work?
- Can a background task outlive the state it touches?
- Is worker-affinity still explicit?

## Red flags

- `detach()` introduced or made harder to avoid.
- Background work with no clear lifetime owner.
- Shutdown paths that no longer synchronize with outstanding work.
