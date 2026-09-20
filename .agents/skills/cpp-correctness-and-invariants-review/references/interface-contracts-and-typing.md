# Interface Contracts and Typing

Load this file when the review question is whether the modified interface still says exactly what it means.

## Review checks

- Are important assumptions explicit, or did the change push them into comments, call order, or hidden conventions?
- Did the interface become less precise, less strongly typed, or easier to misuse?
- Did a helper or wrapper widen accepted inputs without corresponding validation?
- Did a bool, flag pair, nullable parameter, or generic container replace a stronger domain type?

## Red flags

- Optional or nullable inputs introduced where the caller previously had to prove validity.
- Integer, string, or enum values now carrying multiple meanings without a stronger type.
- Interface growth that makes the legal call sequence harder to understand.

## C++ fit

- Favor explicit, narrow, strongly typed contracts.
- If a hierarchy seam was introduced, the abstraction should still be clear and minimal.
