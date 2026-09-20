---
name: cpp-build-and-test-matrix
description: Execute the repo-real build and test matrix for a C++ change. Use when QA must choose the smallest sufficient MaxScale build, install, unit, component, integration, and startup commands, optionally split by build type or target, and classify failures by compile, link, test, runtime, or environment cause.
---

# C++ Build and Test Matrix

Run the real checks. Coverage claims come after commands.

## Workflow

- Read `AGENTS.md`, the handoff, touched targets, and nearby tests before choosing commands.
- Select the smallest sufficient build and test matrix for the changed area and its risk.
- Prefer target-scoped build and focused `ctest -R` first; add `make install` and startup validation when installed artifacts or runtime behavior matter.
- Split by Debug, Release, or alternate target only when the handoff, repo config, or failure mode justifies it.
- Classify each failure before recommending broader reruns.

## Reference map

- [references/maxscale-build-test-matrix.md](references/maxscale-build-test-matrix.md)
  Use for command selection, runtime expectations, and failure bucketing.

## Guardrails

- Do not default to a repo-wide sweep when a narrow matrix is enough.
- Do not claim a matrix entry that was not actually executed.
- Do not collapse compile, test, runtime, and environment failures into a generic "build failed".

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 验证入口

## 构建矩阵

## 测试矩阵

## 失败归因

## 运行态检查

## 未执行项

## Completion criteria

- The matrix is minimal yet sufficient for the risk.
- Failures are bucketed clearly enough for the next owner to act.
