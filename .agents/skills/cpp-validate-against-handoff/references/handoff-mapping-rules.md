# Handoff Mapping Rules

Load this file when turning a handoff into a QA checklist.

## Read in this order

- `AGENTS.md` for repo-level done requirements.
- Architect handoff sections: `目标`, `非目标`, `验收标准`, `QA 验证清单`.
- Developer verification notes only as evidence of execution, not as the source of requirements.

## Mapping rules

- `目标` -> behaviors QA must see happen.
- `非目标` -> behaviors that must not change or claims that must not be inferred.
- `验收标准` + `QA 验证清单` + `AGENTS.md` startup/build rules -> evidence threshold.

## If the handoff is incomplete

- State exactly which section is missing.
- Fall back to the explicit user request and existing behavior only to expose the gap, not to silently expand scope.

## MaxScale reminders

- Runtime-sensitive changes need startup validation.
- "Tests exist" is not enough; executed evidence matters.
