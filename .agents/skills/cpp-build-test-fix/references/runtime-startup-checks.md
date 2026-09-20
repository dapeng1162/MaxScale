# Runtime Startup Checks

Load this file when the change affects runtime behavior, installed modules, configuration, or startup-sensitive code.

## When required

- Module entrypoint or module metadata changes
- Runtime configuration parsing or defaults change
- Router, filter, protocol, monitor, or authenticator runtime behavior changes
- Installed artifact or startup-path changes

## Required checks

- Ensure the relevant build and install step has run.
- Confirm MaxScale starts without errors in the intended local setup.
- Inspect logs or command output for module load, config, or sanitizer failures.
- Confirm the touched module or service initializes successfully.

## MaxScale fit

- Startup validation is a required closeout step for runtime-sensitive changes in this repo.
- A passing build is not sufficient if the change can affect running MaxScale behavior.
