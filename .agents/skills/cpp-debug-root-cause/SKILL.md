---
name: cpp-debug-root-cause
description: Debug C++ failures by collecting evidence first and fixing the smallest verified cause. Use when a developer faces a MaxScale build, test, runtime, or behavioral failure and must gather reproduction steps, logs, stack traces, and recent changes before concluding the root cause and applying a minimal fix.
---

# C++ Debug Root Cause

Debug like an engineer. Do not patch blindly from the first error message.

## Trigger conditions

- Build or link failure after a change
- Failing test with unclear cause
- Runtime regression, startup failure, crash, or sanitizer hit
- Behavior mismatch where the intended contract is not yet proven

## Workflow

- Reproduce the failure reliably.
- Collect logs, stack traces, failing commands, inputs, and recent change context.
- Form the smallest hypothesis that explains the evidence.
- Apply the smallest fix that addresses the proven cause.
- Rerun the failing check first, then the nearest regression checks.

## Reference map

- [references/evidence-checklist.md](references/evidence-checklist.md)
  Use to gather reproducible evidence before changing code again.
- [references/failure-patterns.md](references/failure-patterns.md)
  Use to reason from compile, link, runtime, or behavior symptoms toward likely causes.
- [references/fix-validation.md](references/fix-validation.md)
  Use to validate the minimal fix and avoid overcorrection.

## Guardrails

- Do not edit code before the failure mode is classified.
- Do not pile on speculative fixes.
- Do not call something the root cause if it does not explain the observed evidence.
- Keep the fix smaller than the uncertainty.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 复现条件

## 证据收集

## 最近改动

## 根因判断

## 最小修复

## 回归验证

## 未证实假设

## Completion criteria

- The failure is reproducible or the missing evidence is explicit.
- The proposed fix is tied to the observed cause, not just the symptom.
