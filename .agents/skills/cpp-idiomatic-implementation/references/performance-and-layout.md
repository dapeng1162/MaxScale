# Performance and Layout

Load this file when the touched code is hot-path, allocation-sensitive, or stores many objects.

## Cost model rules

- Do not optimize blindly. Identify whether the code is on a hot request path, startup path, or rare diagnostic path.
- Prefer locality and simple ownership over elaborate abstractions in tight loops.

## Allocation rules

- Avoid heap allocation for tiny short-lived helpers when stack or member storage is enough.
- Avoid wrapper stacks that add extra allocations or dispatch in critical request paths.
- Reuse buffers or containers only when ownership and reset rules stay obvious.

## Layout rules

- Keep hot state compact and keep cold diagnostics or optional metadata separate when the class is frequently touched.
- Prefer contiguous storage when iterating over many homogeneous elements.
- Avoid needless indirection when access frequency is high.
- Empty-base optimization is valid for tiny stateless policy or helper bases when it keeps layout simple.
- Small-object optimization and fast pImpl both require a concrete layout or allocation case, not guesswork.

## API cost rules

- Avoid virtual dispatch in hot code unless the extensibility value is real.
- Use views to avoid copies only when lifetime remains explicit and safe.
- Prefer returning values when moves are cheap and ownership is clearer than output parameters.
- Prefer thin-template approaches when compile-time customization is needed but full template-heavy design would spill across too much code.

## Measurement discipline

- If claiming a performance reason, state the likely cost being avoided: allocation, copy, branchy dispatch, cache footprint, or lock traffic.
- If the benefit is speculative and the code becomes harder to maintain, choose clarity first.

## MaxScale fit

- Request routing, backend reply handling, parser-facing helpers, and large endpoint/session collections are common cost-sensitive areas.
- Worker-affinity correctness outranks micro-optimization.
