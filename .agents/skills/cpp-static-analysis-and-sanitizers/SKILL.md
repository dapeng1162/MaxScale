---
name: cpp-static-analysis-and-sanitizers
description: Run targeted static analysis and sanitizers after a C++ change builds when risk warrants it. Use when a developer needs an extra quality gate for memory, undefined behavior, concurrency, or refactor-heavy changes, and must use repo-real tools such as clang-tidy when available, project checks, and ASan, UBSan, or TSan without overstating coverage.
---

# C++ Static Analysis and Sanitizers

Use extra quality gates when the risk class justifies them.

## Trigger conditions

- Memory ownership or lifetime-sensitive changes
- Concurrency, worker-affinity, or late-callback changes
- Undefined-behavior-prone code such as casts, arithmetic edge cases, or object lifetime tricks
- Refactors that compile and pass tests but still carry low-confidence risk

## Workflow

- Start only after the code builds and the primary verification path has run.
- Load only the relevant references from `references/`.
- Prefer targeted checks on touched files or targets.
- Choose tools based on bug class and environment availability.

## Reference map

- [references/tool-selection.md](references/tool-selection.md)
  Use for deciding whether `clang-tidy`, project checks, or compiler-driven gates are available and worthwhile.
- [references/sanitizer-matrix.md](references/sanitizer-matrix.md)
  Use for choosing ASan, UBSan, or TSan based on the failure mode.
- [references/triage-rules.md](references/triage-rules.md)
  Use for deciding which findings block the change and how to rerun targeted checks.

## Guardrails

- Do not promise repo-wide static analysis coverage that was not run.
- Do not invent a `clang-tidy` integration that the repo does not define.
- Do not reconfigure sanitizer builds by default for trivial edits.
- If a tool is missing or impractical, state the gap explicitly.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 启用条件

## 工具顺序

## 检查重点

## 问题分级

## 阻塞条件

## Done when

## Completion criteria

- The extra quality gates are justified by the change risk.
- The reported coverage matches the tools actually run.
