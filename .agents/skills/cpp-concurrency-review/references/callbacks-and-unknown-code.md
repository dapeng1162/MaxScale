# Callbacks and Unknown Code

Load this file when the reviewed code calls callbacks, virtual functions, external helpers, or dispatch logic while synchronized.

## Review checks

- Does the change call unknown or externally overridable code while holding a lock?
- Can the callback reenter the same object, touch the same lock, or trigger teardown?
- Did a formerly local helper become a callback or dispatch boundary without rethinking lock scope?

## Red flags

- Lock-held callbacks.
- Callback-triggered reentry into guarded state.
- Unknown code execution inside a critical section.

## MaxScale fit

- Late callbacks, worker handoff, and reply dispatch paths often hide this class of bug.
