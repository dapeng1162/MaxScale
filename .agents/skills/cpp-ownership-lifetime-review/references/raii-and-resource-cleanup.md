# RAII and Resource Cleanup

Load this file when the change acquires or releases resources, including locks.

## Review checks

- Is every acquired resource still released structurally, not by convention?
- Did the diff introduce manual cleanup steps that callers must remember?
- Does the destructor remain the real owner of cleanup responsibility for owned resources?
- Are locks still managed through RAII rather than manual `lock()` / `unlock()` pairs?

## Red flags

- Manual `open` / `close`, `init` / `shutdown`, or `lock` / `unlock` protocols without scoped ownership.
- Cleanup paths split across branches, flags, or late callbacks.
- Resource release depending on a success path rather than object lifetime.

## MaxScale fit

- Session teardown, endpoint release, backend handles, and lock scope should remain structurally clear.
- If cleanup is not obvious under timeout, error, or cancellation, the review should treat it as risk.
