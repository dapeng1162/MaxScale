# Triage Rules

Load this file after a static-analysis or sanitizer run reports findings.

## Blocking findings

- Issues in touched code that indicate correctness, lifetime, race, or UB risk
- Findings that explain an observed test or runtime failure
- Findings that break public-surface safety assumptions

## Usually non-blocking without more evidence

- Style-only noise outside the touched area
- Existing legacy warnings unrelated to the change
- Tool false positives that do not reproduce under the actual code path

## Rerun rules

- Fix the highest-confidence touched-code issue first.
- Rerun the narrowest failing tool invocation that proves the fix.
- If a sanitizer found a real bug, rerun the reproducer and the relevant tests after the fix.

## Reporting rules

- Separate “tool unavailable”, “tool ran clean”, and “tool found unrelated noise”.
- Do not collapse them into one vague quality statement.
