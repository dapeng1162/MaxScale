# Special Members, Move, Swap, and Exception Safety

Load this file when the change introduces or modifies copy, move, destruction, swap, or rollback-sensitive code.

## Review checks

- Could the type still be rule-of-zero, but the diff made it lifecycle-heavy?
- If one special member changed, does the whole lifecycle contract still make sense?
- Are move and swap semantics consistent with ownership and invariants?
- If a constructor or assignment step fails, is the object still valid and cleanup still correct?

## Red flags

- Handwritten special members for types that only wrap self-managing members.
- Move or swap code that leaves hidden aliases, partial ownership, or invalid invariants behind.
- Exception-safety claims that depend on unwritten caller behavior.

## Review guidance

- Prefer findings that show where the lifecycle contract became inconsistent.
- Mention rule-of-zero loss when it meaningfully increases defect surface.
