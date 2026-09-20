---
name: cpp-api-abi-boundary-review
description: Review a C++ change for accidental API or ABI expansion. Use when a reviewer must inspect public headers, installed interfaces, virtual or base-class changes, plugin entrypoints, header pollution, leaked implementation details, and whether pImpl or another compile firewall is warranted.
---

# C++ API / ABI Boundary Review

Review the surface area, not just the implementation.

## Workflow

- Trigger this review when the diff touches public or de facto public boundaries.
- Load only the relevant references from `references/`.
- Separate behavior changes from surface-shape changes.
- Check whether the change widened what downstream code, plugins, or widely included headers must now depend on.

## Reference map

- [references/public-surface-and-installed-headers.md](references/public-surface-and-installed-headers.md)
  Use for `include/maxscale/`, installed headers, and externally visible types.
- [references/header-hygiene-and-build-spread.md](references/header-hygiene-and-build-spread.md)
  Use for header leakage, include fan-out, inline growth, and compile-spread risk.
- [references/virtual-hierarchies-and-interface-classes.md](references/virtual-hierarchies-and-interface-classes.md)
  Use for base-class, virtual function, and interface-class stability review.
- [references/pimpl-and-compile-firewalls.md](references/pimpl-and-compile-firewalls.md)
  Use when deciding whether implementation churn should be isolated rather than exposed.

## Guardrails

- Do not flag pImpl as mandatory by reflex.
- Do not treat private `.cc` reshaping as an ABI issue unless it leaks outward.
- Treat public headers, base classes, and plugin entrypoints as stability-sensitive by default.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 公共边界

## 头文件污染

## 继承/虚函数安全性

## ABI 风险

## pImpl / 隔离建议

## 结论

## Completion criteria

- The review distinguishes private reshaping from true surface-area churn.
- Public boundary risk is stated concretely, not generically.
