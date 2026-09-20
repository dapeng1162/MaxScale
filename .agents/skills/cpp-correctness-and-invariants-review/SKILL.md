---
name: cpp-correctness-and-invariants-review
description: Review a C++ change for logical correctness and invariant preservation. Use when a reviewer must check whether interfaces remain explicit and strongly typed, preconditions and postconditions still hold, invalid states became easier to represent, and error, exception, and boundary paths remain correct.
---

# C++ Correctness and Invariants Review

Review whether the logic still says what the code now claims to say.

## Workflow

- Start from the intended behavior implied by the diff.
- Load only the relevant references from `references/`.
- Check interface clarity, invariants, boundary cases, and failure paths.
- Focus on how the change can weaken correctness, not on whether the code looks elegant.

## Reference map

- [references/interface-contracts-and-typing.md](references/interface-contracts-and-typing.md)
  Use for explicitness, strong typing, and boundary clarity.
- [references/invariants-and-state-transitions.md](references/invariants-and-state-transitions.md)
  Use for object invariants, state transitions, and invalid-state risk.
- [references/error-paths-and-boundaries.md](references/error-paths-and-boundaries.md)
  Use for error handling, boundary values, exception paths, and partial-failure review.

## Guardrails

- Do not praise refactors that weaken contracts.
- Do not assume a condition is still guaranteed just because it used to be.
- Treat ambiguous preconditions as a real review smell.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 接口与契约

## 前置/后置条件

## 不变量

## 错误与边界路径

## invalid state 风险

## 结论

## Completion criteria

- The review makes it clear whether the change weakened contracts or invariants.
- Boundary, error, and exception paths are examined rather than assumed.
