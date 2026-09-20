# Static Analysis and Quality Signals

Load this file when lint, warnings, static-analysis, or sanitizer output is part of the review story.

## Review checks

- Did a warning, static-analysis finding, or sanitizer hit point to a correctness issue in the touched code?
- Was a useful quality signal ignored without explanation?
- Is the reported signal actually relevant to the changed risk, or just unrelated noise?

## Reporting guidance

- Prefer high-value signals tied to the change.
- Do not inflate unrelated legacy warnings into review findings.
- Treat sanitizer findings or strong static-analysis signals as material when they explain a plausible defect.
