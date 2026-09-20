# pImpl and Compilation Firewalls

Load this file when deciding whether to hide implementation detail behind an opaque pointer or another compile firewall.

## Use pImpl when

- A public class changes private members frequently.
- The private implementation drags in heavy dependencies that should not leak into the public header.
- ABI or rebuild isolation is valuable enough to justify one more indirection.

## Do not use pImpl when

- The type is module-private or source-local anyway.
- The type is tiny, hot, or frequently constructed and the added allocation/indirection would hurt.
- The only benefit is aesthetic abstraction.

## Alternatives

- Forward declarations plus moving members to `.cc`
- Internal helper objects stored privately in non-public headers
- Narrowing a public header instead of wrapping it

## Decision rule

- Prefer the cheapest compile-firewall that actually solves the churn problem.
- If pImpl is chosen, say what dependency or volatility it is hiding.
