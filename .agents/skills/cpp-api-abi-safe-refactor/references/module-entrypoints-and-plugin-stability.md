# Module Entrypoints and Plugin Stability

Load this file when touching module entrypoints, descriptors, or plugin-facing factory surfaces.

## High-risk surfaces

- `extern "C"` module entrypoints
- `MXS_CREATE_MODULE`
- module descriptor structure contents
- capability declarations and factory signatures expected by the framework

## Rules

- Keep entrypoint signatures, linkage, and initialization expectations stable unless the task explicitly changes them.
- Treat capability flags and module metadata as externally consumed behavior.
- Avoid changing construction order or lifetime assumptions around module creation without a clear reason.

## Refactor guidance

- Prefer internal helper extraction over changing the entrypoint contract.
- Keep private implementation state behind module-private classes or source files.
- If behavior must change, keep the entrypoint shape stable and move the change behind it.

## MaxScale fit

- Routers, filters, protocols, monitors, and authenticators rely on stable module loading conventions.
- A “pure refactor” that breaks module loading is not pure.
