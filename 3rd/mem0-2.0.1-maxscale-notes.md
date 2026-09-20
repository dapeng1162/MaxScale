# mem0 2.0.1 MaxScale patch notes

Patch: `3rd/mem0-2.0.1-maxscale.patch`

This patch is applied to the vendored `mem0-2.0.1.tar.gz` source during CMake extraction. It keeps the upstream archive unchanged and records the MaxScale-specific delta.

## Changes

- Adds optional `maxscale_mem0wrap_tracing.start_span` integration around `OpenAILLM.generate_response`.
- Adds child spans for OpenAI-compatible LLM parameter preparation, REST call execution, and response parsing:
  - `mem0.llm.openai.prepare_params`
  - `mem0.llm.openai.create`
  - `mem0.llm.openai.parse_response`
- Records safe LLM attributes only: model, message count, tool/response-format flags, DeepSeek thinking mode, and token usage when returned by the provider.
- Adds DeepSeek V4 thinking-mode injection for `api.deepseek.com` and `deepseek-v4-*` models.
  - Controlled by `MEM0WRAP_DEEPSEEK_THINKING` or `DEEPSEEK_THINKING`.
  - Valid values are `enabled` and `disabled`.
  - No request mutation happens when the variable is unset or has any other value.
- Preserves the OpenAI-compatible backend fix where the `store` parameter is only sent when explicitly configured.

## Safety constraints

- Does not log or export prompt text, message bodies, API keys, provider keys, embeddings, or SQL parameters.
- Falls back to a no-op span context manager when MaxScale tracing helpers are unavailable, so native mem0 import remains possible outside MaxScale.
