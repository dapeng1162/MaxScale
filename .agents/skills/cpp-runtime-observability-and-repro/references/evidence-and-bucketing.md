# Evidence and Bucketing

Load this file when a QA result must be handed back as actionable evidence.

## Minimum evidence set

- exact command
- exact input, config, or test selector
- expected behavior
- actual behavior
- exit code, assertion, sanitizer signal, or startup error
- relevant log path or short excerpt

## Failure buckets

- build or link
- test logic or assertion
- runtime startup or config
- timing or race
- environment or tooling

## Good handoff shape

- one minimal reproduction path
- one clear failure category
- one concise note on what was and was not ruled out
