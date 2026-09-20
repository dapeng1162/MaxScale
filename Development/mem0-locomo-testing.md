# MaxScale mem0wrap LoCoMo Testing

本说明记录如何对当前 MaxScale `mem0wrap` 路线做 LoCoMo/LOCOMO 测试。

## 结论先行

- 官方 `snap-research/locomo` 更偏“直接给模型喂长对话”的评测。
- 对当前 MaxScale `mem0wrap`，更合适的入口是 `/workspaces/mem0/evaluation`，因为它已经把 LoCoMo 改造成 memory-system benchmark。
- 当前 MaxScale 已经具备 `MemoryClient(host=maxscale)` 兼容层，因此可以把 evaluation harness 直接打到 `mem0protocol + mem0wrap` HTTPS listener。

## DeepSeek 配置

截至 `2026-04-17`，DeepSeek 官方兼容 API 可用配置是：

- `base_url=https://api.deepseek.com/v1`
- `model=deepseek-chat` 或 `deepseek-reasoner`

注意：

- `DeepSeek-V3.2` 不能直接作为 API `model` 使用；官方 `/v1/models` 当前返回的是 `deepseek-chat` 和 `deepseek-reasoner`。
- DeepSeek 当前不提供可直接用于 MaxScale `mem0` 的 `/v1/embeddings` 接口，因此需要单独的 embedding provider。

## 百炼配置

截至 `2026-04-17`，阿里云百炼 OpenAI 兼容模式可直接用于当前 runner：

- `base_url=https://dashscope.aliyuncs.com/compatible-mode/v1`
- 推荐文本模型：
  - `qwen3.6-plus`
  - `kimi-k2.5`
  - `MiniMax-M2.5`
  - `glm-5.1`
- 推荐 embedding：
  - `text-embedding-v4`

说明：

- 以上模型名既来自百炼官方模型文档，也已通过 `GET /compatible-mode/v1/models` 实测返回。
- `text-embedding-v4` 支持自定义维度；对 LOCOMO 建议至少使用 `1024` 维，兼顾质量与成本。

## 当前仓库里的执行方式

新增 runner：

- [mem0_locomo_runner.py](/workspaces/maxscale/system-test/scripts/mem0_locomo_runner.py)

这个 runner 会做五件事：

1. 在未指定外部 embedding provider 时，启动一个本地 OpenAI-compatible hash embedding shim
2. 直接准备 mem0wrap tenant schema、tenant role、vector/history/message 表和授权
3. 从 LoCoMo 原始数据裁一个 smoke 子集：前几段 session + 这些 session 内可回答的问题
4. 生成临时 MaxScale `mem0protocol + mem0wrap` 配置并启动 MaxScale
5. 调 `/workspaces/mem0/evaluation` 跑 `add -> search -> evals`

## Smoke 命令

### DeepSeek + 本地 embedding shim

```bash
DEEPSEEK_API_KEY='...'
python3 system-test/scripts/mem0_locomo_runner.py \
  --llm-api-key "$DEEPSEEK_API_KEY" \
  --dataset-path /tmp/locomo/data/locomo10.json \
  --session-limit 2 \
  --conversation-limit 1 \
  --question-limit 5
```

### 百炼 + `text-embedding-v4`

```bash
BAILIAN_API_KEY='...'
python3 system-test/scripts/mem0_locomo_runner.py \
  --llm-base-url https://dashscope.aliyuncs.com/compatible-mode/v1 \
  --llm-api-key "$BAILIAN_API_KEY" \
  --llm-model qwen3.6-plus \
  --embedding-base-url https://dashscope.aliyuncs.com/compatible-mode/v1 \
  --embedding-api-key "$BAILIAN_API_KEY" \
  --embedding-model text-embedding-v4 \
  --embedding-dimensions 1024 \
  --judge-base-url https://dashscope.aliyuncs.com/compatible-mode/v1 \
  --judge-api-key "$BAILIAN_API_KEY" \
  --judge-model qwen3.6-plus \
  --dataset-path /tmp/locomo/data/locomo10.json \
  --session-limit 2 \
  --conversation-limit 1 \
  --question-limit 5 \
  --run-id bailian-qwen-smoke
```

输出目录默认在：

- `/workspaces/maxscale/.build/mem0_locomo/deepseek-smoke/`

关键输出：

- `results/mem0_results_top_<k>_filter_False_graph_False.json`
- `results/mem0_metrics.json`

## 解释边界

- runner 默认仍可使用本地 hash shim 作为便宜 smoke。
- 当指定 `--embedding-base-url / --embedding-model` 时，runner 会直接把 MaxScale `mem0wrap` worker 的 embedding 请求切到外部 OpenAI-compatible provider。
- 使用真实 embedding provider 时，runner 会按 `--embedding-dimensions` 创建 tenant vector 表，因此维度必须与实际 embedding 模型请求保持一致。
