# Public Surface and Installed Headers

Load this file when a change touches `include/maxscale/` or any header that other modules or external integrations may include.

## Treat these as high risk

- Installed headers under `include/maxscale/`
- Public enums, structs, classes, and inline functions
- Template-visible implementation details
- Headers included transitively by many modules

## Rules

- Keep public headers minimal and durable.
- Prefer forward declarations over includes when possible.
- Do not expose implementation-only containers, helper classes, or private state types.
- Avoid moving non-essential inline logic into public headers.

## Compatibility checks

- Did a public signature change?
- Did a class layout or member visibility change in a publicly visible type?
- Did a new include broaden compile dependencies for downstream code?
- Did an internal helper become part of a de facto public contract?

## MaxScale fit

- `include/maxscale/router.hh` and `include/maxscale/filter.hh` are stability-sensitive examples.
- Public headers are also documentation surfaces. Churn there affects both rebuild cost and implementation freedom.
