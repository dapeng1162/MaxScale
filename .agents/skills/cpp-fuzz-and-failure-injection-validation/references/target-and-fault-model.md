# Target and Fault Model

Load this file when choosing fuzz-style inputs or injected faults.

## Good targets

- protocol decoders
- SQL or command parsers
- config loaders
- network message handlers
- file or serialization readers

## Adversarial input shapes

- malformed input
- truncated input
- oversized input
- repeated or duplicate fields
- invalid enum, token, or flag

## Fault models

- timeout
- disconnect or reset
- backend error reply
- I/O failure
- resource pressure or allocation failure when injectable

## Scope rule

Stop at the smallest adversarial set that matches the handoff risk. Broad random fuzzing is optional, not the default.
