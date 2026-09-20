---
name: cpp-test-strategy
description: Define the test strategy for each C++ design option. Use when an architect must describe unit, integration, regression, concurrency, exception-path, and boundary testing for MaxScale changes, including mock or fake guidance and test sequencing, in a fixed Chinese structure.
---

# C++ Test Strategy

Define validation coverage before implementation starts.

## Prerequisites

- Start after design options have been evaluated.
- Reuse the recommended-option contract when describing must-have early tests.

## Required work

- For each design option, define focused unit, integration, and regression coverage.
- Call out concurrency, race, timeout, cancellation, and exception-path tests when the design touches async or worker-owned behavior.
- Identify edge cases, invalid config, startup/runtime failure paths, and cleanup behavior.
- Recommend mock, stub, or fake usage where real dependencies are expensive or unstable.
- Distinguish tests that must be written first from tests that can follow later.
- Include MaxScale startup validation when the changed behavior can affect runtime initialization or module loading.

## Guardrails

- Do not claim coverage that does not map to a concrete test seam.
- Keep the strategy proportional to the option risk.
- Prefer focused component tests over broad system tests unless integration risk demands end-to-end coverage.

## Output contract

Produce Chinese output. For each option, use exactly these headings:

### 方案 N

#### 单元测试点

#### 集成测试点

#### 回归测试点

#### 并发/竞态/异常路径测试

#### 边界条件

#### mock/stub/fake 的建议

#### 哪些必须先写测试，哪些可以后补

## Completion criteria

- Every option has a concrete validation outline.
- The recommended option has clear first-test guidance.
- Runtime-sensitive changes include startup validation.
