---
name: cpp-idiomatic-implementation
description: Choose the smallest sufficient modern C++ implementation idiom before editing. Use when implementing or refactoring C++ where idiomatic design choices matter, and a developer must classify the problem first, prefer standard-library and modern ownership rules selectively, avoid over-engineered idioms by default, and explain ABI/build, concurrency, and test impact.
---

# C++ Idiomatic Implementation

Classify the problem first, then choose the smallest sufficient idiom.

## Prerequisites

- Start after `cpp-implement-from-handoff`.
- Read the local code shape before choosing abstractions.

## Primary goals

- Preserve correctness first.
- Prefer readability and maintainability over cleverness.
- Prefer standard library facilities and language features before custom idioms.
- Prefer modern value and resource-management idioms over manual lifetime control.
- Minimize ABI churn, compile-time cost, and unnecessary abstraction.
- Make ownership, lifetime, threading behavior, and test impact explicit.

## Workflow

- Produce a short pre-coding checklist before editing.
- Choose one primary problem classification and optionally one secondary classification:
  - resource / lifetime
  - interface boundary
  - value / copy / move
  - static generic
  - runtime polymorphism
  - performance / layout
  - concurrency / robustness
- `no special idiom` is a valid answer for trivial work. Say so explicitly when that is the simplest correct design.
- Load only the relevant references from `references/`.
- Choose the least powerful idiom that solves the real problem.
- Explain what you are not using and why.

## Reference map

- [references/problem-classification-and-decision-rules.md](references/problem-classification-and-decision-rules.md)
  Use first for primary and secondary classification, preferred idiom families, caution zones, common defaults, and the final self-check.
- [references/ownership-and-lifetimes.md](references/ownership-and-lifetimes.md)
  Use for ownership transfer, borrowing, RAII, async lifetime, and pointer rules.
- [references/special-members-and-value-semantics.md](references/special-members-and-value-semantics.md)
  Use for rule of zero, move/copy policy, and constructor/destructor choices.
- [references/generic-techniques-and-static-polymorphism.md](references/generic-techniques-and-static-polymorphism.md)
  Use for CRTP, traits, tag dispatch, function objects, and other compile-time variation tools.
- [references/polymorphism-and-interfaces.md](references/polymorphism-and-interfaces.md)
  Use for interface seams, runtime vs static polymorphism, and public API shape.
- [references/performance-and-layout.md](references/performance-and-layout.md)
  Use for hot-path allocation, object layout, locality, and cost-sensitive decisions.
- [references/concurrency-and-threading.md](references/concurrency-and-threading.md)
  Use for synchronization boundaries, scoped locking, thread-safe facades, and queue handoff decisions.
- [references/testing-implications-and-closeout.md](references/testing-implications-and-closeout.md)
  Use for test impact, mock or fake choices, invariant coverage, mandatory error-path tests, and optional post-coding closeout notes.
- [references/maxscale-fit-checklist.md](references/maxscale-fit-checklist.md)
  Use to pressure-test choices against worker affinity, session/backend lifetime, and MaxScale patterns.

## Required rules

- Prefer standard library and language features before custom idioms.
- Prefer value semantics.
- Do not use raw pointers to transfer ownership.
- If ownership must transfer, prefer `std::unique_ptr`.
- Use `std::shared_ptr` only when shared lifetime is intentional and unavoidable.
- Follow rule of zero unless there is a concrete need to own a non-self-managing resource.
- Do not stretch `string_view`, spans, or references across uncertain async lifetimes.
- Always state ABI/build impact, concurrency impact if any, and test impact.

## Guardrails

- Do not introduce abstraction layers without a real seam.
- Do not default to templates or inheritance when a plain local type is sufficient.
- Do not use “modern C++” features just because they are available.
- Do not use advanced idioms for their own sake.
- Keep the choice aligned with nearby MaxScale code unless the current local pattern is the bug.

## Output contract

Before coding, produce Chinese output with exactly these top-level headings and in this order:

## 问题分类

## 候选习语

## 选用习语

## 不采用的替代方案

## 所有权/生命周期影响

## ABI/构建影响

## 并发影响

## 测试影响

## 实现计划

If the idiom rationale is surfaced after coding, use exactly these top-level headings:

## 变更说明

## 应用的习语

## 为什么这是最简单可接受设计

## reviewer 关注点

## QA 关注点

## 后续风险或清理项

## Completion criteria

- The chosen idiom matches the dominant problem.
- Ownership and lifetime rules are explicit before editing starts.
- Test implications and build-surface impact are stated before editing starts.
