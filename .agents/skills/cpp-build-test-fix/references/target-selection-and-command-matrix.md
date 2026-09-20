# Target Selection and Command Matrix

Load this file when choosing the smallest sufficient verification commands.

## Baseline commands from `AGENTS.md`

- `make -j8 -C .build`
- `make install -C .build`
- `ctest --test-dir .build --output-on-failure`

## Selection rules

- If the touched CMake target is known, prefer `make -j8 -C .build <target...>` over a full build.
- If runtime behavior, module loading, or installed artifacts matter, run `make install -C .build`.
- If the relevant tests can be narrowed, prefer `ctest --test-dir .build -R "<regex>" --output-on-failure`.
- If the subsystem has a dedicated testing document, follow that narrower command set first.

## Typical choices

- Local implementation-only change with clear target:
  - build affected target(s)
  - run nearest unit or component tests
- Router, protocol, or filter behavior change:
  - build affected target(s)
  - run focused `ctest -R`
  - run startup validation if runtime-sensitive
- Changes that affect installed modules or runtime config:
  - build
  - install
  - startup validation

## MaxScale fit

- `Development/pgreadwritesplit-testing.md` is a model for subsystem-specific narrowing.
- Full `ctest --test-dir .build --output-on-failure` is the fallback, not the default first move.
