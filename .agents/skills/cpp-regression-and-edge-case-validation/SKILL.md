---
name: cpp-regression-and-edge-case-validation
description: Validate regression and edge-case risk from the handoff instead of expanding into random extra tests. Use when QA must map old behavior, exception paths, config combinations, null or empty inputs, limit values, and invalid inputs to concrete coverage for the changed C++ area.
---

# C++ Regression and Edge-Case Validation

Turn stated risks into coverage. Do not add random extra cases.

## Workflow

- Start from the handoff risks, changed behavior, and existing tests.
- Map each named risk or preserved behavior to one concrete regression or edge-case check.
- Cover previous expected behavior, exceptional paths, config combinations, null or empty inputs, extreme values, and invalid input only where they matter to the touched surface.
- Distinguish missing coverage from cases that are explicitly out of scope.

## Reference map

- [references/risk-to-regression-coverage.md](references/risk-to-regression-coverage.md)
  Use for choosing regression, negative-path, and boundary checks that match the changed surface.

## Guardrails

- Do not ask for "more cases" without a risk mapping.
- Do not treat the happy path as regression coverage.
- Do not skip negative or exceptional paths when parsing, routing, config, or state transitions changed.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 风险映射

## 旧行为回归

## 异常路径

## 边界与错误输入

## 结论

## Completion criteria

- Each requested check ties back to a named risk or preserved behavior.
- Regression, negative, and boundary coverage are separated clearly.
