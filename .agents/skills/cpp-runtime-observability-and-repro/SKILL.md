---
name: cpp-runtime-observability-and-repro
description: Turn QA failures into minimal, reproducible, actionable evidence. Use when QA must capture trigger conditions, commands, logs, assertion or return-code evidence, and bucket the issue as build, logic, timing, runtime, or environment so a developer or reviewer can pick it up directly.
---

# C++ Runtime Observability and Repro

Reduce a failure to the smallest reproducible and observable form.

## Workflow

- Start when a build, test, install, or runtime step fails, flakes, or stays ambiguous.
- Reproduce with the smallest stable command set.
- Capture trigger input, config, logs, exit code, assertion or sanitizer signal, and any ordering clues that matter.
- Reduce the report to the shortest sequence another engineer can rerun.
- Classify the failure before handing it off.

## Reference map

- [references/evidence-and-bucketing.md](references/evidence-and-bucketing.md)
  Use for the minimum evidence set and failure categories.

## Guardrails

- Do not stop at "test failed".
- Do not mix reproduction steps with speculative root cause.
- Do not hide environment blockers inside logic or runtime failures.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 最小复现步骤

## 触发条件

## 观测证据

## 问题归类

## 交接信息

## Completion criteria

- Another engineer can rerun the failure from the report.
- Evidence and failure category are clear even if root cause is still unknown.
