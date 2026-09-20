# Error Paths and Boundaries

Load this file when the review must stress error handling, exception safety, or boundary behavior.

## Review checks

- Are all early-return, failure, timeout, and cancellation paths still valid?
- Did the change add a new branch without corresponding error handling or rollback?
- Are empty, null, zero, one-element, max-size, or protocol-edge inputs still handled safely?
- If exceptions are possible in this code path, does the new code preserve invariants and cleanup?

## Red flags

- Success-path refactor that leaves old error handling assumptions behind.
- Boundary checks moved or removed without an equivalent replacement.
- Newly introduced “can’t happen” branches with no clear enforcement.

## Reporting guidance

- Prefer findings that point to a concrete missed path or boundary case.
- If the risk is only plausible but not proven, explain the missing guard or missing test that leaves it unresolved.
