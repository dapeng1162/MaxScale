---
name: cpp-concurrency-review
description: Review a C++ change for concurrency and synchronization risk. Use when the diff touches locks, worker-affinity, async callbacks, thread lifecycle, shared state, or queue handoff, and a reviewer must check lock discipline, critical sections, callback safety, detach misuse, lock-data cohesion, and shared-ownership ambiguity.
---

# C++ Concurrency Review

Review the synchronization story, not just the happy-path behavior.

## Workflow

- Trigger this review when the diff touches locks, threads, callbacks, worker-owned state, or async dispatch.
- Load only the relevant references from `references/`.
- Check lock scope, callback behavior, thread lifetime, and shared-state ownership together.
- Focus on race-enabling changes even if the code still looks orderly.

## Reference map

- [references/locking-and-critical-sections.md](references/locking-and-critical-sections.md)
  Use for RAII locking, critical-section scope, and multi-lock discipline.
- [references/callbacks-and-unknown-code.md](references/callbacks-and-unknown-code.md)
  Use for lock-held callbacks, unknown code execution, and async reentry.
- [references/thread-lifecycle-and-detach.md](references/thread-lifecycle-and-detach.md)
  Use for thread ownership, detach risk, and shutdown interaction.
- [references/lock-data-cohesion-and-shared-ownership.md](references/lock-data-cohesion-and-shared-ownership.md)
  Use for lock-to-data mapping, guarded state boundaries, and shared-ownership ambiguity.

## Guardrails

- Do not assume a lock means the change is safe.
- Do not reduce concurrency review to “looks thread-safe”.
- Treat widened critical sections and muddled ownership as real risk even before a race is proven.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 锁与临界区

## 回调与未知代码

## 线程生命周期

## 数据与锁对应关系

## 共享所有权风险

## 结论

## Completion criteria

- The review checks lock discipline, callback hazards, and thread lifetime together.
- Findings tie the concurrency hazard to an actual race or shutdown scenario.
