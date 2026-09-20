# Tool and Triage Matrix

Load this file when choosing extra quality gates or classifying their results.

## Repo-grounded facts

- `.build/compile_commands.json` is available for compile-command-based tools.
- Compiler warnings already matter because normal builds use `-Werror`.
- The checked-in repo docs do not define a mandatory global `clang-tidy` pipeline, so use it opportunistically when available.

## Tool selection

- `clang-tidy -p .build <file...>` for touched-file rule checks when compile commands exist.
- Existing project rule checks first if they already cover the touched area.
- ASan for out-of-bounds, use-after-free, double-free, and lifetime-sensitive code.
- UBSan for undefined behavior, invalid casts, overflow-like UB, and object lifetime misuse.
- TSan for race, lock-order, or cross-thread state risk when the executed path can actually trigger it.

## Triage rules

- Crash, sanitizer hit, or proven rule violation in touched code -> blocking.
- Clearly unrelated pre-existing noise -> non-blocking only if called out explicitly.
- Missing tool, incompatible build mode, or unexercised path -> coverage gap, not a pass.
