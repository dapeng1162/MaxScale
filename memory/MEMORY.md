# MaxScale Memory

本项目文档记录开发过程中的重要实现细节和决策。

## 项目记录

### pp_pg_query 表名和函数名提取
- **记录文件**: [pg_query_implementation.md](./pg_query_implementation.md)
- **状态**: ✅ 已完成 (Phase 1 + Phase 2)
- **主要内容**: 为 PostgreSQL 解析器插件添加了表名和函数名提取能力
- **实现日期**: 2026-02-28
