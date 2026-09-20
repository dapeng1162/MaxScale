---
name: cpp-interface-contracts
description: Turn a chosen C++ design option into an implementation contract. Use when an architect must define concrete classes, interfaces, ownership, thread-safety, error handling, configuration, and backward-compatibility rules for a MaxScale change in a fixed Chinese format.
---

# C++ Interface Contracts

Convert the chosen design into an implementation-ready contract.

## Prerequisites

- Start only after `cpp-design-option-evaluation` has selected a recommended option.
- Apply this skill only to the recommended option, not to every option.

## Required work

- Identify new and modified classes, interfaces, factories, enums, callbacks, and config surfaces.
- Define ownership and lifetime boundaries for objects, buffers, sessions, workers, and backend state.
- Define thread-safety rules, worker-affinity rules, and allowed cross-thread handoffs.
- Define error handling strategy, propagation rules, logging expectations, and failure cleanup behavior.
- Define configuration knobs, defaults, validation expectations, and precedence where needed.
- Define backward-compatibility impact on config, behavior, public headers, and persisted assumptions.

## Guardrails

- Do not leave ownership ambiguous.
- Do not leave thread transitions implicit.
- Do not add config unless it materially improves safety or usability.
- Keep the contract minimal and sufficient for implementation.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 新增/修改的类和接口

## ownership 规则

## 线程安全约束

## 错误处理策略

## 配置项与默认值

## backward compatibility 影响

## Completion criteria

- The implementer can start coding without guessing object boundaries or failure behavior.
- Ownership, concurrency, and compatibility constraints are explicit.
