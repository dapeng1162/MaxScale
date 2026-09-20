# Virtual Hierarchies and Interface Classes

Load this file when the diff touches inheritance, base classes, virtual functions, or interface-like types.

## Review checks

- Did a base-class contract change without all overrides being reconsidered?
- Did a new virtual function, default behavior, or override alter subclass expectations?
- Is an interface class still minimal and stable, or did it start carrying implementation detail?
- Did the hierarchy become harder to reason about from the public contract alone?

## Red flags

- Virtual additions that silently widen subclass obligations.
- Interface types carrying state, policy, or helper logic that makes them less stable.
- Override safety depending on call-order assumptions not stated in the interface.
