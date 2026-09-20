# Error, Boundary, and Regression Coverage

Load this file when the diff changes behavior that can fail, saturate, or regress subtly.

## Review checks

- Did the tests cover the changed error path, timeout, cancellation path, or invalid input path?
- Did the tests cover relevant boundary values or state edges?
- Was a regression test added or updated when the change fixes a concrete bug?
- Are old tests now asserting the wrong contract?

## Red flags

- Only happy-path tests added for a change centered on failure handling.
- Boundary-sensitive code changed without boundary-sensitive tests.
- Bug fix with no regression protection.
