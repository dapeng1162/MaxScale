---
name: cpp-sanitizer-and-static-check-validation
description: Run and interpret sanitizer and static-check signals after primary validation. Use when QA must raise confidence with repo-available tools such as clang-tidy, project rule checks, and ASan, UBSan, or TSan, and report what was actually covered, what findings block release, and what remains unchecked.
---

# C++ Sanitizer and Static-Check Validation

Use extra gates to raise confidence, not to replace primary verification.

## Workflow

- Start after the build and test matrix completes, or when a failure points directly to memory, UB, or concurrency risk.
- Choose the smallest tool set that matches the risk and the available environment.
- Prefer touched-file or touched-target `clang-tidy` and existing project checks over repo-wide sweeps.
- Use sanitizer runs only when the build mode and exercised path make the result meaningful.
- Separate blocking defects from noise, known unrelated findings, and unavailable tooling.

## Reference map

- [references/tool-and-triage-matrix.md](references/tool-and-triage-matrix.md)
  Use for tool selection, expected coverage, and result classification.

## Guardrails

- Do not imply that `clang-tidy` is mandatory if the repo does not wire it globally.
- Do not state sanitizer coverage for paths that were not executed.
- Do not replace missing tool execution with hand-wavy manual confidence.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 触发原因

## 检查矩阵

## 结果解读

## 阻塞问题

## 覆盖缺口

## Completion criteria

- The extra gates match the real risk.
- The reported confidence matches the tools and paths that actually ran.
