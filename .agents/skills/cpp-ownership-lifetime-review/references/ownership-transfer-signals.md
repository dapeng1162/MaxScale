# Ownership Transfer Signals

Load this file when the diff changes pointer, reference, handle, or view usage.

## Review checks

- Did a raw pointer or reference start behaving like an owner?
- Did an argument or return type stop telling the truth about who keeps an object alive?
- Did a borrowed view, span, or string view outlive the source object more easily after the change?
- Did shared ownership appear where singular ownership used to be clear?

## Red flags

- Ownership transfer hidden behind raw pointers, references, or opaque helper names.
- A moved object still being treated like an aliasable live object.
- Shared ownership added mainly to suppress lifetime reasoning.

## MaxScale fit

- `GWBUF`, session, endpoint, backend, and callback-carried state should make move or borrow semantics obvious.
- Borrowed objects crossing worker or callback boundaries deserve extra suspicion.
