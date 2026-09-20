---
name: cpp-implementation-handoff
description: Produce a final implementation handoff for developer, reviewer, and QA after the architecture decision is complete. Use when an architect must convert the chosen MaxScale C++ plan into a fixed Chinese execution brief with scope, steps, validation, and role-specific checkpoints.
---

# C++ Implementation Handoff

Produce the final execution brief after the plan is decision complete.

## Prerequisites

- Start only after discovery, option evaluation, interface contracts, and test strategy are complete.
- Base the handoff on the recommended option and its agreed constraints.

## Required work

- Define the target outcome and explicit non-goals.
- Break implementation into ordered steps with a safe development sequence.
- Identify file-level change scope and nearby files that constrain review.
- Define acceptance criteria and verification checkpoints.
- Provide reviewer focus areas and QA validation items.

## Guardrails

- Do not reopen design alternatives in this stage.
- Keep the handoff actionable for developer, reviewer, and QA.
- Keep scope boundaries explicit to avoid unrelated changes.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 目标

## 非目标

## 实现步骤

## 文件级改动范围

## 验收标准

## 开发顺序

## reviewer 关注点

## QA 验证清单

## Completion criteria

- The developer can implement directly from the handoff.
- Reviewer and QA expectations are explicit.
- Acceptance criteria map back to the chosen design and test strategy.
