---
name: cpp-design-option-evaluation
description: Evaluate multiple implementable C++ design options after discovery. Use when an architect must compare at least two realistic MaxScale-compatible approaches, explain the relevant design patterns and tradeoffs, and recommend one option in a fixed Chinese structure.
---

# C++ Design Option Evaluation

Evaluate multiple feasible solutions after discovery.

## Prerequisites

- Start only after `cpp-architecture-discovery` has completed.
- Reuse the discovered constraints, risk hotspots, and protected areas.

## Workflow

- Produce at least 2 implementable options.
- Start from the problem shape, then load only the relevant reference files from `references/`.
- Compare patterns that are actually plausible in the touched subsystem instead of listing every known pattern.
- Explain why each pattern fits or does not fit the current codebase.
- Compare intrusiveness, runtime cost, testability, and extensibility.
- End with one recommended option and a short rationale.

## Reference map

Load these files on demand:

- [references/creational-patterns.md](references/creational-patterns.md)
  Use for creation, instantiation families, lifecycle setup, and dependency injection tradeoffs.
- [references/structural-patterns.md](references/structural-patterns.md)
  Use for interface adaptation, wrappers, layering, and abstraction-vs-implementation separation.
- [references/behavioral-patterns.md](references/behavioral-patterns.md)
  Use for runtime behavior selection, request flow, eventing, state transitions, and command pipelines.
- [references/cpp-techniques-and-tradeoffs.md](references/cpp-techniques-and-tradeoffs.md)
  Use for C++-specific mechanisms such as type erasure, CRTP, variant, RAII, and runtime-vs-compile-time tradeoffs.
- [references/maxscale-fit-checklist.md](references/maxscale-fit-checklist.md)
  Use to pressure-test every option against worker affinity, lifecycle cleanup, backend state, startup/runtime behavior, and nearby MaxScale patterns.

## Required work

- Choose only patterns that are relevant to the task.
- Cover common comparisons when they are plausible, including:
  - Strategy vs template policy
  - Factory Method vs Abstract Factory vs dependency injection
  - Adapter vs Bridge vs Facade
  - Observer / pub-sub vs Command / Chain of Responsibility
  - State vs explicit branch logic
  - Decorator vs Proxy
- It is valid to compare other patterns from the references when they better match the code shape.
- Explain why each pattern fits or does not fit the current codebase.
- Compare intrusiveness, runtime cost, testability, and extensibility.
- End with one recommended option and a short rationale.

## Guardrails

- Do not invent options that conflict with discovered ownership, lifecycle, or worker-affinity constraints.
- Prefer existing MaxScale patterns over novel abstractions unless the new abstraction clearly reduces risk.
- Reject options that require touching protected areas without strong justification.
- Avoid loading unrelated reference files; keep context tight.
- Prefer category-specific references over repeating pattern catalogs in the main skill body.

## Output contract

Produce Chinese output. For each option, use exactly these headings:

### 方案 N

#### 核心思路

#### 适合的设计模式

#### 为什么选这个模式，不选什么

#### 对现有代码侵入性

#### 运行时开销

#### 可测试性

#### 未来扩展性

After all options, add:

## 推荐方案

- Name the chosen option.
- State why it is preferred in this codebase now.
- State what risk is accepted by choosing it.

## Completion criteria

- At least 2 options are viable.
- The recommendation follows from the discovered constraints.
- The tradeoffs are specific enough for interface design.
- The pattern comparison is category-appropriate rather than generic.
