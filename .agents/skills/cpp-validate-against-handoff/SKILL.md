---
name: cpp-validate-against-handoff
description: Turn an architect or developer handoff into a compact QA validation checklist. Use when QA must derive what the change should do, what behavior must not change, and what evidence counts as passing from the handoff, explicit user criteria, and AGENTS.md instead of inventing requirements.
---

# C++ Validate Against Handoff

Validate the real contract, not an imagined one.

## Workflow

- Start from the architect handoff if one exists, then the developer closeout, user request, and `AGENTS.md`.
- Extract only three things: target behavior, protected unchanged behavior, and passing evidence.
- Prefer explicit statements from `## 目标`, `## 非目标`, `## 验收标准`, `## QA 验证清单`, and repo-level done rules.
- If a needed requirement is missing, record the gap instead of filling it with assumptions.

## Reference map

- [references/handoff-mapping-rules.md](references/handoff-mapping-rules.md)
  Use for mapping handoff sections and repo done criteria into a compact QA checklist.

## Guardrails

- Do not convert reviewer concerns or developer guesses into acceptance criteria unless the handoff says so.
- Do not widen scope beyond the agreed goal.
- Do not silently infer unchanged behavior when the contract is unclear.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 本次改动要实现什么

## 哪些行为不该变化

## 哪些证据才算通过

## Completion criteria

- The checklist is grounded in the handoff and repo policy.
- Target behavior, non-goals, and evidence are clearly separated.
