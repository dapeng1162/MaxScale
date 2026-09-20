# Fix Validation

Load this file after a root cause hypothesis is chosen.

## Minimal-fix rule

- Fix the proven cause first, not every nearby smell.
- Keep the patch smaller than the uncertainty in the diagnosis.

## Validation order

- Rerun the exact failing command or reproducer first.
- Rerun the nearest focused regression tests next.
- Rerun runtime startup validation if the bug affected startup or runtime behavior.

## Reporting rules

- State what evidence changed after the fix.
- State which assumptions remain unproven.
- If the reproducer is gone but broader coverage was not run, state that gap explicitly.
