---
name: cpp-api-abi-safe-refactor
description: Refactor C++ implementation details while keeping external interfaces stable where possible. Use when a developer touches public headers, installed APIs, plugin entrypoints, or refactors code that risks header pollution, ABI breakage, compile dependency growth, or unnecessary public-surface expansion.
---

# C++ API / ABI Safe Refactor

Change the implementation without casually changing the surface.

## Trigger conditions

- Touching `include/maxscale/` or other installed/public headers.
- Touching module entrypoints, exported factory signatures, or `MXS_CREATE_MODULE`.
- Refactoring code that risks moving private details into headers.
- Changing class layout or inline code that may widen rebuild impact or ABI exposure.

## Workflow

- Load only the relevant references from `references/`.
- Separate implementation changes from surface changes.
- Identify what must stay source-compatible, ABI-stable, or simply low-churn inside this repo.
- Decide whether compile-firewalling or header cleanup is enough, or whether pImpl is justified.

## Reference map

- [references/public-surface-and-installed-headers.md](references/public-surface-and-installed-headers.md)
  Use for `include/maxscale/`, public enums, structs, templates, and installed header impact.
- [references/module-entrypoints-and-plugin-stability.md](references/module-entrypoints-and-plugin-stability.md)
  Use for `MXS_CREATE_MODULE`, module descriptors, and plugin-facing stability checks.
- [references/header-hygiene.md](references/header-hygiene.md)
  Use for include minimization, forward declarations, and header pollution control.
- [references/pimpl-and-compilation-firewalls.md](references/pimpl-and-compilation-firewalls.md)
  Use when deciding whether pImpl or another compile firewall is worth the cost.

## Guardrails

- Do not widen a public or de facto public interface without a concrete requirement.
- Do not export implementation-only types through headers.
- Do not reach for pImpl by reflex; justify it with real churn or dependency isolation benefits.
- If a compatibility break is required, say so explicitly instead of hiding it in a refactor.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 变更面

## 必须保持稳定的接口

## API/ABI 风险检查

## 头文件与依赖控制

## pImpl / 编译防火墙建议

## 兼容性结论

## Completion criteria

- The stability-sensitive surface is explicit.
- The refactor path minimizes unnecessary API, ABI, or compile-dependency churn.
