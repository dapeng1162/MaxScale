# MaxScale Agents Team

This directory contains a repo-local prompt pack for a reusable MaxScale delivery team.

The files here are a base configuration, not an executable runtime integration. They define:

- one shared team manifest under `.agents/teams/`
- one prompt file per role under `.agents/roles/`
- repo-local skill overlays under `.agents/skills/`
- shared repo context, guardrails, and handoff order

Current team:

- `maxscale_core`: a generic MaxScale engineering team for planning, implementation, review, and QA

Layout:

- `.agents/teams/`: team manifests
- `.agents/roles/`: role prompt files
- `.agents/skills/`: repo-local skill-style overlays referenced by role prompts

Extension model:

- Keep shared policy in the team manifest.
- Keep role behavior in the per-role prompt files.
- Add future task-specific overlays as separate files instead of expanding the base prompts until they become noisy.
- Treat `.agents/skills/` as repo-local prompt assets, not as globally installed Codex skills.

Suggested refinement path:

1. Add task overlays for areas like `mem0`, `pgreadwritesplit`, or `router/core`.
2. Add optional acceptance checklists for runtime-sensitive changes.
3. Add automation-specific fields only if a real loader or runner is introduced later.

Architect skill pack:

- The `architect` role now orchestrates a fixed five-stage chain for non-trivial planning:
  1. `cpp-architecture-discovery`
  2. `cpp-design-option-evaluation`
  3. `cpp-interface-contracts`
  4. `cpp-test-strategy`
  5. `cpp-implementation-handoff`
- Each stage is defined by a `SKILL.md` under `.agents/skills/<skill-name>/`.
- These skill files are referenced explicitly by the role prompt; there is no assumption of automatic loader support.
- The skill prompts stay in English for maintainability, while the required deliverable headings stay in Chinese.

Developer skill pack:

- The `developer` role now orchestrates a hybrid implementation flow:
  - always: `cpp-implement-from-handoff`, `cpp-idiomatic-implementation`, `cpp-build-test-fix`
  - conditional: `cpp-api-abi-safe-refactor`, `cpp-static-analysis-and-sanitizers`, `cpp-debug-root-cause`
- The developer skills are also defined by `SKILL.md` files under `.agents/skills/<skill-name>/`.
- Progressive disclosure is used where needed through `references/` folders so the base skill stays focused on triggers, workflow, and output contracts.
- The prompts stay in English, while structured stage artifacts use fixed Chinese headings when surfaced.

Reviewer skill pack:

- The `code_reviewer` role now orchestrates a risk-first review flow:
  - always: `cpp-diff-risk-triage`, `cpp-correctness-and-invariants-review`, `cpp-test-and-validation-review`
  - usually for C++ diffs: `cpp-ownership-lifetime-review`
  - conditional: `cpp-api-abi-boundary-review`, `cpp-concurrency-review`
- The reviewer skills are also defined by `SKILL.md` files under `.agents/skills/<skill-name>/`.
- Progressive disclosure is used where needed through `references/` folders so the base skill stays focused on diff triage, trigger conditions, and output contracts.
- The reviewer prompts stay in English, while structured staged artifacts use fixed Chinese headings when surfaced.

QA skill pack:

- The `qa` role now orchestrates an acceptance-first validation flow:
  - always: `cpp-validate-against-handoff`, `cpp-build-and-test-matrix`
  - usually for behavior, config, protocol, or error-path changes: `cpp-regression-and-edge-case-validation`
  - conditional: `cpp-concurrency-and-shutdown-validation`, `cpp-sanitizer-and-static-check-validation`, `cpp-runtime-observability-and-repro`, `cpp-fuzz-and-failure-injection-validation`
- The QA skills are also defined by `SKILL.md` files under `.agents/skills/<skill-name>/`.
- Progressive disclosure is used where needed through `references/` folders so the base skill stays focused on acceptance mapping, executed validation, and failure handoff.
- The QA prompts stay in English, while structured staged artifacts use fixed Chinese headings when surfaced.
