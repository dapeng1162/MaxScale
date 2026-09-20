# MaxScale Build and Test Matrix

Load this file when selecting validation commands or classifying failures.

## Baseline entrypoints from `AGENTS.md`

- `make -j8 -C .build`
- `make install -C .build`
- `ctest --test-dir .build --output-on-failure`

## Selection rules

- Prefer target-specific builds when the touched CMake target is known.
- Prefer `ctest --test-dir .build -R "<regex>" --output-on-failure` when tests can be narrowed meaningfully.
- Run `make install -C .build` before startup validation when installed modules, plugins, or config wiring matter.
- Add a second build mode or alternate target only when behavior differs by configuration or the first result suggests it.

## Failure buckets

- compile
- link
- test assertion or behavior
- runtime startup or module loading
- environment or tooling

## MaxScale fit

- Runtime-sensitive changes are not done until startup is checked.
- If the environment blocks execution, record the exact blocked command and missing prerequisite.
