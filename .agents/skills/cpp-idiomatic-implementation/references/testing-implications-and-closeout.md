# Testing Implications and Closeout

Load this file when stating the testing impact of an idiomatic choice or when surfacing the rationale after coding.

## Before coding

Every non-trivial implementation should state:

- what is easier to test because of the chosen idiom
- what is harder to test
- what should be mocked, stubbed, or faked
- which invariants need dedicated tests
- which error paths or concurrency paths are mandatory before merge

## Typical guidance

- Interface seams often make backend, time, retry, or dispatch behavior easier to fake.
- RAII-based cleanup often makes error-path testing clearer because cleanup becomes structural.
- Template-heavy or CRTP-heavy designs can make focused unit tests harder if the seam disappears into compile-time wiring.
- Shared ownership and async lifetime tricks usually require more teardown and race-oriented tests.

## After coding

If the idiom rationale is surfaced after implementation, cover:

- what changed
- which idiom or idioms were actually used
- why the result is the simplest acceptable design
- what reviewers should inspect closely
- what QA should verify
- which cleanup items or follow-up risks remain
