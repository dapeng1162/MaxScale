---
name: cpp-concurrency-and-shutdown-validation
description: Validate concurrency and shutdown safety for C++ changes that touch threads, locks, async callbacks, or worker-owned state. Use when QA must check manual lock or unlock risk, lock ordering, lock-held callbacks, detach misuse, shutdown coordination, and lock-to-data binding instead of only trusting happy-path tests.
---

# C++ Concurrency and Shutdown Validation

Check the synchronization story and the teardown story together.

## Workflow

- Trigger this validation when the change or failure involves threads, mutexes, callbacks, queues, workers, or background tasks.
- Review structural risk and executed evidence together; concurrency confidence does not come from tests alone.
- Check manual lock discipline, multi-mutex ordering, callbacks under lock, thread ownership, and shutdown or teardown sequencing.
- Prefer targeted stress, repeated start-stop, or teardown-path validation when such checks exist.

## Reference map

- [references/concurrency-and-shutdown-checklist.md](references/concurrency-and-shutdown-checklist.md)
  Use for structural concurrency checks and shutdown-oriented validation hints.

## Guardrails

- Do not equate "uses a mutex" with safe.
- Do not ignore shutdown paths because steady-state tests pass.
- Do not bless `detach()` or manual `lock()` and `unlock()` without an explicit safety story.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 线程与共享状态

## 锁与获取顺序

## 持锁代码与回调

## 关闭路径

## 结论

## Completion criteria

- Structural hazards and executed shutdown evidence are both addressed.
- The result explains why the code is safe, unsafe, or still unproven under concurrency or teardown.
