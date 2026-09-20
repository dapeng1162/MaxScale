# Tool Selection

Load this file when deciding whether extra quality gates should run after build and test pass.

## Repo-grounded facts

- The repo exports `compile_commands.json` from `.build/`.
- Compiler warnings already matter because the build uses `-Werror`.
- The repo defines sanitizer CMake options, but it does not define a mandatory project-wide `clang-tidy` pipeline in the checked-in docs.

## Selection rules

- Prefer touched-file or touched-target analysis over repo-wide sweeps.
- Use `clang-tidy -p .build <file...>` only if the tool is available and the file has useful compile commands.
- Use existing project checks first when they already cover the risk.
- Treat style-only reformatting tools as separate from static-analysis gates.

## If a tool is unavailable

- State the missing tool or missing compile command context.
- Do not replace it with a hand-wavy “manual review passed”.
- Continue with the best available gate if it still adds confidence.
