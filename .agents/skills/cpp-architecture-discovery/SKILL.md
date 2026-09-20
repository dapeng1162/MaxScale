---
name: cpp-architecture-discovery
description: Discover the existing C++ architecture before proposing changes. Use when an architect or planner must inspect a MaxScale subsystem first, identify module boundaries, entrypoints, state flow, thread model, extension points, historical baggage, and protected areas, and output a fixed Chinese discovery report without design proposals.
---

# C++ Architecture Discovery

Inspect code before proposing solutions.

## Required inputs

- Read the user request and acceptance criteria.
- Read `AGENTS.md` and nearby analysis documents for the touched subsystem.
- Read the current implementation, nearby tests, config declarations, and entrypoints.

## Required analysis

- Identify module boundaries and ownership boundaries.
- Identify the core classes, interfaces, factories, and lifecycle controllers.
- Identify the main entrypoints, callback paths, worker handoffs, and startup/runtime hooks.
- Identify the thread model, worker affinity, synchronization assumptions, and state transitions.
- Identify extension points, plugin boundaries, and integration seams.
- Identify historical baggage, compatibility constraints, and code that is risky to reshape.
- Identify the areas that should change last or not at all unless strictly necessary.

## Guardrails

- Do not propose a solution in this stage.
- Do not compare design options in this stage.
- Prefer facts from code over inference; label inferences explicitly.
- Call out async ownership and late-callback cleanup whenever MaxScale session or backend lifecycle is involved.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 当前架构摘要

- Summarize the current subsystem shape, core classes, entrypoints, thread model, and state flow.

## 关键依赖图

- Describe the dependency graph in text form.
- Show the most important control-flow or ownership edges.

## 受影响文件范围

- List the likely touched files and nearby files that constrain the design.
- Separate probable edit targets from read-only reference files when useful.

## 风险热点

- Highlight extension points, historical baggage, worker-affinity risks, lifecycle traps, and compatibility hazards.
- Include an explicit `哪里最不该动` callout.

## Completion criteria

- The discovery is solution-free.
- The output is concrete enough to support option evaluation.
- The protected areas and risk hotspots are explicit.
