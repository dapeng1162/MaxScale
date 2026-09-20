# Executed Validation and Target Selection

Load this file when reviewing whether the right checks were run, not just whether they exist.

## Review checks

- Were the most relevant build and test targets actually run?
- If runtime behavior changed, was install and startup validation performed?
- Was the executed validation narrow but sufficient, or broad but still missing the real risk?
- Is an environment blocker being mistaken for successful validation?

## MaxScale fit

- `AGENTS.md` defines the baseline build, install, and `ctest` entrypoints.
- Runtime-sensitive changes should not stop at a compile-only or test-only claim.
