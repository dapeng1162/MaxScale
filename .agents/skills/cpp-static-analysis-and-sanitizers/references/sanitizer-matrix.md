# Sanitizer Matrix

Load this file when deciding whether to run ASan, UBSan, or TSan.

## ASan

- Use for suspected use-after-free, out-of-bounds access, double free, invalid lifetime, or heap corruption.
- Repo support: `-DWITH_ASAN=ON`

## UBSan

- Use for undefined behavior risk: invalid casts, bad arithmetic assumptions, overflow-adjacent issues, object lifetime misuse, or illegal enum / pointer operations.
- Repo support: `-DWITH_UBSAN=ON`

## TSan

- Use for data races, missing synchronization, unsafe callback overlap, or worker-affinity violations with a real concurrent reproducer.
- Repo support: `-DWITH_TSAN=ON`

## Selection rules

- Pick the sanitizer that matches the dominant risk first.
- Do not enable all sanitizers by default.
- Treat sanitizer reconfiguration as justified overhead, not routine closeout for trivial edits.

## MaxScale fit

- ASan and UBSan usually fit ownership and UB regressions.
- TSan is most useful for worker, callback, and race-sensitive changes with a plausible reproducer.
