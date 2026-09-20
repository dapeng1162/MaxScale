---
name: cpp-fuzz-and-failure-injection-validation
description: Validate parser, protocol, config, network, or file-handling changes with fuzz-style inputs and failure injection when ordinary tests miss the real risk. Use when QA must explore malformed inputs, disconnects, timeouts, and resource or backend failures without overstating coverage.
---

# C++ Fuzz and Failure-Injection Validation

Use adversarial inputs and injected faults only where they match the real surface.

## Workflow

- Trigger this validation for protocol, SQL, config parsing, network message handling, file parsing, serialization, or explicit fault-tolerance risks in the handoff.
- Identify a narrow target and fault model first.
- Reuse existing fuzz hooks, negative tests, or fault-injection helpers when the repo already has them.
- Exercise malformed, truncated, oversized, repeated, timeout, disconnect, and resource-pressure scenarios that fit the touched surface.
- Report the exact fault model and the executed evidence.

## Reference map

- [references/target-and-fault-model.md](references/target-and-fault-model.md)
  Use for selecting meaningful adversarial inputs and injected fault types.

## Guardrails

- Do not invent a full fuzzing harness for a tiny change unless the repo already provides one.
- Do not treat arbitrary random input as meaningful coverage without a target model.
- Do not overclaim failure-path coverage if faults were only reasoned about and not actually injected.

## Output contract

Produce Chinese output with exactly these top-level headings and in this order:

## 适用入口

## 模糊输入覆盖

## 故障注入覆盖

## 关键证据

## 风险结论

## Completion criteria

- The adversarial cases match the touched surface.
- The report makes clear what was executed, what was simulated, and what remains uncovered.
