# Concurrency and Shutdown Checklist

Load this file when the touched area involves locks, threads, callbacks, or teardown.

## Structural checks

- Prefer RAII lock guards over manual `lock()` and `unlock()`.
- If multiple mutexes are acquired, the order must stay explicit and consistent.
- Avoid calling unknown code, callbacks, or blocking operations while holding a lock unless the contract proves it is safe.
- Avoid `detach()` unless thread lifetime and shutdown ownership are unmistakably safe.
- Keep the mapping between protected data and its mutex clear.

## Execution hints

- Repeated start and stop
- timeout or cancellation path
- late callback during teardown
- worker stop while background activity is still in flight

## What counts as weak evidence

- One happy-path run with no contention
- Code comments that claim safety without matching ownership or lock discipline
