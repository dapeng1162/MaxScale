# MaxScale Fit Checklist

Load this file before finalizing an idiomatic choice in MaxScale runtime code.

## Required checks

- Check whether the ownership model respects worker affinity.
- Check whether session and backend teardown remain explicit.
- Check whether deferred callbacks can outlive the objects they reference.
- Check whether a public header, module entrypoint, or config surface is being widened accidentally.
- Check whether the chosen idiom matches nearby MaxScale patterns closely enough to stay maintainable.

## Prefer these directions

- Prefer explicit lifecycle controllers over scattered boolean state.
- Prefer small local helpers over subsystem-wide abstraction churn.
- Prefer value-like helper types for parsed/configured data.
- Prefer explicit non-owning observations over ambiguous pointer ownership.

## Red flags

- Shared ownership introduced only to “make lifetime problems go away”.
- Borrowed views stored past async boundaries.
- Templates introduced into public or widely included headers without a concrete need.
- New heap indirection added on a hot request path without a measurable reason.
