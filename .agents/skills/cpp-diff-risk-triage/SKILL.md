---
name: cpp-diff-risk-triage
description: Read a C++ diff first and classify risk before deeper review. Use when a reviewer must identify touched entrypoints, state, resources, threads, and protocol boundaries, then report only blocking, high, or medium risks with concrete reasoning, reproduction clues, and blast radius instead of style-only commentary.
---

# C++ Diff Risk Triage

Start from the diff. Classify risk before writing review comments.

## Required work

- Read the diff first, then inspect the nearby implementation only where the diff points.
- Identify which parts of the change touch:
  - entrypoints or externally visible behavior
  - state transitions or invariants
  - resource ownership or lifetime
  - locks, threads, worker-affinity, or async callbacks
  - protocol or API boundaries
- Report only `blocking`, `high`, or `medium` risks.
- Suppress style-only commentary unless it hides a real bug, regression, or verification gap.
- For each finding, explain:
  - why it can break
  - how it is likely to reproduce
  - how wide the impact is

## Guardrails

- Review like the owner of the code, not like a formatter.
- Do not front-load speculative nits before concrete correctness risk.
- Do not dilute a real defect with low-value commentary.
- If there are no blocking, high, or medium findings, say so directly and mention only residual risk that still matters.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 风险总览

## blocking

## high

## medium

## 未覆盖但应关注

## 复现与影响范围

## Completion criteria

- The review starts from touched risk surfaces, not generic commentary.
- Findings are limited to meaningful severities.
- Each finding explains breakage mechanism, reproduction path, and blast radius.
