# Failure Taxonomy

Load this file as soon as a build or test step fails.

## Compile failure

- Symptoms: syntax errors, missing includes, type mismatches, invalid overloads, template instantiation failures.
- Fix compile failures before looking at test behavior.

## Link failure

- Symptoms: undefined references, duplicate definitions, missing symbols, bad linkage shape.
- Check signature drift, moved definitions, and entrypoint/export mismatches.

## Test failure

- Symptoms: assertion failure, mismatched output, changed routing behavior, failing expectation.
- Decide whether the code regressed, the test is stale, or the handoff implied a behavior change.

## Runtime / startup failure

- Symptoms: MaxScale fails to start, module fails to load, config parse error, crash, sanitizer report.
- Treat as higher priority than broadening test coverage.

## Environment blocker

- Symptoms: missing dependency, unavailable service, sandbox limit, tool missing, unrelated infra failure.
- State it explicitly and avoid pretending the code was validated.

## Stale or bad test assumption

- Symptoms: code behavior matches the approved change but the test still expects the old contract.
- Update the test only after confirming the new behavior is intended.

## Fix order

- Compile
- Link
- Runtime / startup
- Failing targeted tests
- Broader follow-up tests
