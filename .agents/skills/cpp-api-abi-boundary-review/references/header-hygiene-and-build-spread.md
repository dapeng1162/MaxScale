# Header Hygiene and Build Spread

Load this file when the diff adds includes, inline logic, templates, or implementation detail to headers.

## Review checks

- Did the change leak implementation detail into a header?
- Did a widely included header pick up a heavy dependency or extra inline logic?
- Could a forward declaration or source-file move keep the surface smaller?
- Did compile coupling grow without corresponding value?

## Red flags

- Non-essential includes added to public or widely included headers.
- Template or inline expansion used where a `.cc` definition would suffice.
- Header-only convenience that increases rebuild spread and locks in detail.
