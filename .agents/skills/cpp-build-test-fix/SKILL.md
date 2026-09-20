---
name: cpp-build-test-fix
description: Build, test, and fix immediately after implementing a C++ change. Use when a developer must select the smallest sufficient MaxScale build and test targets, classify failures as compile, link, behavior, runtime, environment, or stale-test issues, and keep verification as a required closeout step.
---

# C++ Build, Test, Fix

Verify the change immediately. Do not stop at a patch.

## Prerequisites

- Start after implementation changes are in place.
- Read `AGENTS.md` and any touched subsystem testing document before choosing commands.

## Workflow

- Select the smallest sufficient build and test set for the touched area.
- Run the build first, then the most relevant tests, then runtime startup validation if needed.
- Classify failures before changing code again.
- Fix the failure class in the right order instead of mixing hypotheses.

## Reference map

- [references/target-selection-and-command-matrix.md](references/target-selection-and-command-matrix.md)
  Use for choosing build targets, install steps, and the smallest relevant `ctest` scope.
- [references/failure-taxonomy.md](references/failure-taxonomy.md)
  Use to classify what broke before patching again.
- [references/runtime-startup-checks.md](references/runtime-startup-checks.md)
  Use when the change affects running MaxScale behavior, module loading, config, or startup.

## Guardrails

- Do not claim verification you did not run.
- Do not default to a full build or full test sweep when a narrower check is enough.
- Do not keep patching after a failure until you have classified it.
- If the environment blocks verification, state the blocker and the exact missing check.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 验证范围

## 最小构建/测试集合

## 失败分类

## 修复顺序

## 运行态验证

## Done when

## Completion criteria

- The chosen validation set is justified by the touched area.
- Failures are classified before the next code change.
- Runtime startup is included when the change can affect running MaxScale behavior.
