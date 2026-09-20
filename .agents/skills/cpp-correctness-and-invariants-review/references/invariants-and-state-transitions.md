# Invariants and State Transitions

Load this file when the review concerns internal consistency or lifecycle logic.

## Review checks

- What must always be true before and after the touched function or state transition?
- Did the change make it easier to create a partially initialized or partially torn-down object?
- Are state transitions still explicit, or did the diff spread them across more branches and flags?
- If the object crosses async or worker boundaries, are liveness and teardown still obvious?

## Red flags

- New booleans or sentinel states that overlap with existing state tracking.
- State mutation split across multiple helpers without a single invariant owner.
- Cleanup or rollback that depends on “remembering” to call something later.

## MaxScale fit

- Session, endpoint, backend, and worker-owned state are invariant-heavy areas.
- If a change loosens a lifecycle assumption, treat it as correctness risk even if tests still pass.
