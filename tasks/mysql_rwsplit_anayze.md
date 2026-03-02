# 背景
当前需要给maxscale添加读写分离的能力，需要首先分析mysql读写分离的实现

# 需求
分析和总结当前mysql读写分离实现的结构设计，核心模块的分工， 关键的流程

# 详细要求
1. 对mysql协议处理的核心流程，画成流程图ascii格式
2. 要求不包含causal_reads，retry_failed_reads，delayed_retry， transaction_replay， optimistic_trx等高级功能，专注于分析读写分离基础的逻辑，包括各种mysql命令的处理以及sql类型（select，IUD，DDL等）协议上下相关的逻辑
3. 以md的格式输出分析结果
4. 需要涉及protocol，router，monitor这几部分s

# 参考指引
1. 文档说明在 Documentation/Routers/ReadWriteSplit.md
2. mysql读写分离的核心逻辑实现在 server/modules/routing/readwritesplit
3. maxscale的框架实现在 server/core
4. mysql的sql解析（Query classfier）实现在server/modules/parser_plugin/pp_sqlite， 其中也包含了对sql类型的判断