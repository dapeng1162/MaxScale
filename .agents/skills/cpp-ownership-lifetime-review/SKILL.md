---
name: cpp-ownership-lifetime-review
description: Review a C++ change for ownership, lifetime, RAII, and exception-safety regressions. Use when a reviewer must check whether ownership transfer became implicit, resources are still managed structurally, rule-of-zero opportunities were lost, and destructor, move, swap, lock, or exception behavior remains consistent.
---

# C++ Ownership and Lifetime Review

Look for the bugs that come from unclear ownership and lifetime drift.

## Workflow

- Start from the touched objects, buffers, sessions, endpoints, and callbacks.
- Load only the relevant references from `references/`.
- Check ownership transfer, cleanup structure, special members, and exception-safety assumptions.
- Call out lifecycle complexity that is unnecessary, not just bugs that already manifest.

## Reference map

- [references/ownership-transfer-signals.md](references/ownership-transfer-signals.md)
  Use for raw pointer, reference, view, and handle semantics.
- [references/raii-and-resource-cleanup.md](references/raii-and-resource-cleanup.md)
  Use for destructor-backed cleanup, manual protocols, and resource release structure.
- [references/special-members-move-swap-and-exception-safety.md](references/special-members-move-swap-and-exception-safety.md)
  Use for rule of zero, move behavior, swap consistency, and exception safety.
- [references/lock-lifetime-and-thread-owned-state.md](references/lock-lifetime-and-thread-owned-state.md)
  Use when resource lifetime interacts with lock scope, worker ownership, or async teardown.

## Guardrails

- Do not assume ownership is clear because the code compiles.
- Do not let “works in practice” excuse hidden transfer or cleanup obligations.
- Treat unnecessary lifecycle complexity as real review signal when it raises defect probability.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## ownership 信号

## 生命周期复杂度

## RAII 与资源释放

## 析构/move/swap 一致性

## 异常安全

## 结论

## Completion criteria

- Ownership transfer, cleanup structure, and lifecycle complexity are reviewed explicitly.
- Findings distinguish proven defects from risky ambiguity.
