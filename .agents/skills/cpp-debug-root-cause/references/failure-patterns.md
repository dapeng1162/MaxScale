# Failure Patterns

Load this file when turning evidence into a likely cause.

## Compile failures

- Usually point to missing includes, signature drift, invalid templates, or bad type assumptions.
- Check the first real compiler error, not only the last cascade.

## Link failures

- Often indicate moved definitions, mismatched declarations, bad linkage, or missing target wiring.
- Check whether a refactor changed visibility or compilation unit ownership.

## Test failures

- Distinguish between true behavior regression, stale expectation, and hidden environment dependence.
- Compare the architect handoff or intended behavior against the failing assertion.

## Runtime failures

- Module load issues often point to entrypoint, install, config, or dependency problems.
- Crashes often point to lifetime, ownership, or invalid state transition mistakes.

## Concurrency failures

- Look for late callbacks, missing synchronization, or work crossing the wrong worker boundary.
- Require stronger evidence than “it sometimes fails”.
