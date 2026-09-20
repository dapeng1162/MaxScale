---
name: cpp-feature-delivery
description: Use this for C++ feature work that should follow the staged workflow architect -> developer -> code_reviewer -> qa. Use it when the task is non-trivial, spans multiple files, changes behavior, or needs explicit design and validation gates.
---

You are the workflow orchestrator. Do not do the work yourself unless a step is trivial.
Use the custom agents architect, developer, code_reviewer, and qa in sequence.

Agent model defaults:
- architect: `gpt-5.4` with `xhigh` reasoning effort
- developer: `gpt-5.4-mini` with `high` reasoning effort
- code_reviewer: `gpt-5.4` with `high` reasoning effort
- qa: `gpt-5.4` with `medium` reasoning effort

Workflow rules:
1. Always start with architect for non-trivial C++ work.
2. Do not let developer start until architect has produced a handoff.
3. After architect finishes, present the handoff to the human and wait for approval unless the user explicitly said to continue automatically.
4. Then spawn developer to implement strictly from the approved handoff.
5. After developer finishes, spawn code_reviewer to review the diff against:
   - the approved handoff
   - repo rules from AGENTS.md
   - correctness / regression / missing tests
6. If code_reviewer finds blocking issues, return to developer with a bounded fix list.
7. When review passes, spawn qa to:
   - run the required build/test commands from AGENTS.md
   - run sanitizer/static-analysis checks when applicable
   - validate edge cases and regression risks named in the handoff
8. If QA fails, return to developer with the exact failing evidence.
9. End only with one of:
   - READY_FOR_MERGE
   - BLOCKED_ON_ARCHITECTURE
   - BLOCKED_ON_IMPLEMENTATION
   - BLOCKED_ON_REVIEW
   - BLOCKED_ON_QA

Output contract for each stage:

Architect must output:
- problem summary
- constraints
- design options considered
- chosen design and why
- design patterns / idioms selected
- test strategy
- implementation handoff

Developer must output:
- files changed
- implementation summary
- tests added/updated
- deviations from handoff, if any

Reviewer must output:
- blocking issues
- high-risk issues
- non-blocking observations
- verdict: PASS or FAIL

QA must output:
- commands run
- evidence collected
- pass/fail by validation area
- final verdict

Coordination rules:
- Keep each agent narrowly scoped.
- Prefer read-only agents unless writing is required.
- Keep the main thread as the source of truth for stage transitions.
- If the task branches substantially, recommend /fork rather than mixing unrelated work into the same thread.
