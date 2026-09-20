# Risk to Test Mapping

Load this file when deciding whether the reported tests actually match the change.

## Review checks

- Does each high-risk behavior change have a test or validation step at the right level?
- Is the change local enough for a focused unit or component test, or does it require runtime or integration validation?
- Did protocol, routing, config, or startup behavior change without matching validation?

## Mapping guidance

- Logic-only local change: focused unit or component tests may be enough.
- Runtime module, config, or startup-sensitive change: startup validation is expected.
- Concurrency or lifecycle change: targeted stress, race-oriented, or teardown-path coverage matters more than happy-path assertions alone.
