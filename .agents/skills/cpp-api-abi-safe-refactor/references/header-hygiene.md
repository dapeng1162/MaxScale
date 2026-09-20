# Header Hygiene

Load this file when a refactor risks pushing implementation detail into headers or increasing include fan-out.

## Rules

- Keep definitions in `.cc` files unless they must be inline, templated, or constexpr-visible.
- Do not place non-inline function definitions in headers.
- Minimize includes and prefer forward declarations where legal.
- Avoid `using namespace` and broad convenience includes in headers.
- Move private helpers to unnamed namespaces, source-local helpers, or private/internal headers.

## Smells

- Adding a large dependency include to a widely used header for one private detail.
- Introducing templates only to avoid writing a small `.cc` helper.
- Exposing concrete implementation members just to save a getter or helper.

## MaxScale fit

- Header growth multiplies rebuild impact in this repo.
- Internal headers under `server/core/internal/` or module-local headers are safer places for private detail than `include/maxscale/`.
