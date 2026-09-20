---
name: cpp-test-and-validation-review
description: Review whether a C++ change was validated against its real risk. Use when a reviewer must check that tests and executed verification cover the touched behavior, including error paths, boundary conditions, regressions, runtime startup checks, and useful static-analysis or sanitizer signals.
---

# C++ Test and Validation Review

Review whether the verification matches the risk, not whether tests merely exist.

## Workflow

- Start from the actual risk surfaced by the diff and the reported verification.
- Load only the relevant references from `references/`.
- Map the highest-risk behaviors to expected tests or checks.
- Distinguish missing tests from missing execution and from low-value or noisy quality signals.

## Reference map

- [references/risk-to-test-mapping.md](references/risk-to-test-mapping.md)
  Use for mapping behavior risk to the expected test level.
- [references/error-boundary-and-regression-coverage.md](references/error-boundary-and-regression-coverage.md)
  Use for checking error paths, edge cases, and regression coverage.
- [references/executed-validation-and-target-selection.md](references/executed-validation-and-target-selection.md)
  Use for reviewing whether the right targets and runtime checks were actually run.
- [references/static-analysis-and-quality-signals.md](references/static-analysis-and-quality-signals.md)
  Use for interpreting lint, static analysis, or sanitizer signals when they matter.

## Guardrails

- Do not treat “some tests exist” as enough.
- Do not flag every missing test under the sun; focus on the real risk of this change.
- Do not overstate the value of static-analysis noise unrelated to the touched code.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 风险点到测试映射

## 缺失测试

## 缺失验证步骤

## 已有验证的盲区

## 静态检查/质量信号

## 结论

## Completion criteria

- The review connects risk to expected verification concretely.
- Missing coverage is framed as a real regression or confidence gap, not a generic wishlist.
