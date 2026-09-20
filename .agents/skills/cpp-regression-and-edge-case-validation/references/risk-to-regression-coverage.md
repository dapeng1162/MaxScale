# Risk to Regression Coverage

Load this file when mapping handoff risk to concrete validation.

## Core mapping

- Preserved old behavior -> rerun the nearest existing success-path check.
- Error handling or fallback logic -> add a negative-path or failure-path check.
- Config changes -> cover the intended config plus one invalid or conflicting combination.
- Parser, protocol, or routing changes -> cover valid input, malformed input, and boundary size or count.
- State transition changes -> cover retry, partial failure, or teardown-adjacent behavior if relevant.

## Boundary checklist

- null or missing input
- empty input
- minimum or maximum value
- invalid enum, flag, or token
- duplicated or conflicting configuration

## MaxScale fit

- Router and protocol changes usually need invalid-input coverage, not only happy-path assertions.
- Config-sensitive changes should be checked with both a valid config and a failure-mode config when feasible.
