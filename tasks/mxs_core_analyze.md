# 背景
当前需要给maxscale添加读写分离的能力，需要首先分析MXS的核心框架

# 需求
分析maxscale的代码组织，核心框架

# 详细要求

1. 分析maxscale代码的组织，核心的抽象，各对象的组织关系以及功能
2. 以md的格式输出

# 参考
1. 核心逻辑在 server/core
2. 可以从Documentation/Getting-Started/Configuration-Guide.md 配置中了解各组件的关系
3. 可以顺着include/maxscale/routing.hh 找关键线索