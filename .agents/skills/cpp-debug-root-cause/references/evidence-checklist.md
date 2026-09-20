# Evidence Checklist

Load this file before touching code again after a failure.

## Collect these first

- Exact failing command
- Exact failing test name or runtime action
- Relevant input, config, or request payload
- Compiler, linker, runtime, or sanitizer output
- Stack trace or crash site if available
- Files and symbols touched by the recent change
- Last known good behavior when it is known

## Reproduction rules

- Reduce the reproducer only if it still triggers the same failure.
- Keep the command and environment details written down.
- If the failure is flaky, record that explicitly and collect timing or concurrency clues.

## MaxScale fit

- Capture startup logs for module or config failures.
- Capture worker, session, endpoint, or backend lifecycle context when the failure is asynchronous.
