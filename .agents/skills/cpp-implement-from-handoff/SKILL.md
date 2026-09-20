---
name: cpp-implement-from-handoff
description: Turn an architect handoff or approved plan into a strict file-level C++ implementation plan before editing. Use when a developer must execute Goal, Context, Constraints, and Done when reliably, map the work to concrete classes and files, preserve forbidden interfaces, and avoid reopening design unless blocked.
---

# C++ Implement From Handoff

Execute the plan. Do not redesign it.

## Prerequisites

- Read the architect handoff if one exists.
- Read the touched code, nearby tests, and repo guidance from `AGENTS.md`.
- If no handoff exists, synthesize a small internal handoff from the request and code context before editing.

## Required work

- Restate the execution target as `Goal`, `Context`, `Constraints`, and `Done when`.
- Map the handoff to concrete files, classes, functions, tests, and build targets.
- Identify interfaces, headers, entrypoints, or config surfaces that must not be widened.
- Order the work so foundational edits land before dependent edits.
- Keep the plan implementation-oriented. Do not reopen design alternatives unless a correctness blocker is found.

## Guardrails

- Do not convert this stage into a new architecture discussion.
- Do not blur file ownership or completion criteria.
- Call out missing decisions explicitly if the handoff is not executable.
- Prefer the smallest coherent change that satisfies the handoff.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## Goal

## Context

## Constraints

## 文件级实现计划

## 不可改动接口

## 开发顺序

## Done when

## Completion criteria

- The implementation order is concrete enough to start coding immediately.
- The protected interfaces and completion conditions are explicit.
