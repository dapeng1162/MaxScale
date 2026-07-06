# AGENT.md

本文件是 MaxScale 仓库的精简代理工作指南。这里只保留高频约束、常用入口和必须执行的验证要求；长流程、专项测试和背景资料统一通过文档引用提供。

## 1. 项目速览

- 产品：MariaDB MaxScale，数据库代理，支持负载均衡、高可用、读写分离等能力
- 技术栈：C++17、CMake、模块化插件架构
- 高频目录：
  - `server/core/`：核心框架
  - `server/modules/`：协议、路由、过滤器、监控器、认证模块
  - `include/maxscale/`：公共头文件
  - `system-test/`：系统测试
  - `maxctrl/`、`maxgui/`：管理工具

架构与实现分析入口：

- `docs/analysis/mxs_core_framework.md`
- `docs/analysis/mysql_rwsplit_analysis.md`
- `docs/postgres/pg_protocol_analysis.md`
- `docs/postgres/pg_rwsplit_implementation_guide.md`
- `docs/analysis/README.md`

## 2. 工作原则

1. **所有修改先写方案，用户确认后再执行。** 无论修改大小，必须先输出方案（含改动范围、影响面、验证计划），等待用户明确确认后再开始编码。用户明确免除时除外。
2. 只做与当前任务直接相关的改动，不顺手修无关问题，不覆盖用户已有修改。
3. **未经用户明确输入 "commit"，不执行 `git commit`。** 即使测试全部通过，也必须等待用户显式指令后才提交。同样，未经用户明确同意，不执行 `git push`。
4. 变更完成后必须验证受影响的构建与测试；运行时相关改动还要确认 MaxScale 能正常启动。
5. 本文件保持精简，细节优先写到独立文档并在这里引用。

## 3. 常用开发入口

常用命令：

```bash
make -j8 -C .build
make install -C .build
ctest --test-dir .build --output-on-failure
```

CMake 配置参数以 `.vscode/settings.json` 中 `cmake.configureArgs` 为准（构建目录 `.build/`）。如需手动配置：

```bash
cmake .build/ \
  -DCMAKE_INSTALL_PREFIX=/workspaces/run/mxs/ \
  -DCMAKE_INSTALL_SYSCONFDIR=/workspaces/run/mxs/ \
  -DBUILD_POSTGRES=1 \
  -DBUILD_SYSTEM_TESTS=1 \
  -DBUILD_MAXCTRL=1 \
  -DCMAKE_INSTALL_RPATH=/workspaces/run/mxs/lib \
  -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DWITH_SYSTEM_NODEJS=1
  # 其余参数见 .vscode/settings.json cmake.configureArgs
```

详细构建与配置说明：

- `Documentation/Getting-Started/Building-MaxScale-from-Source-Code.md`
- `Documentation/Getting-Started/Configuration-Guide.md`

代码规范与开发约定：

- `Development/coding-style-and-guidelines.md`
- `Development/branching-and-tagging.md`

## 4. 验证要求

- 按改动范围运行最小充分的构建与测试集合。
- 改动影响运行态时，确认 MaxScale 启动无错误。
- 修改 `server/modules/routing/pgreadwritesplit/` 或其紧耦合 PostgreSQL 路由逻辑时，必须执行相关单元测试和 `pg_rwsplit_basic` 集成测试。
- PostgreSQL 读写分离专项环境与完整流程见 `Development/pgreadwritesplit-testing.md`。

## 5. 常用参考文档

- 文档总索引：`Documentation/Documentation-Contents.md`
- REST API：`Documentation/REST-API/API.md`
- MaxCtrl：`Documentation/Reference/MaxCtrl.md`
- PostgreSQL 监控：`Documentation/Monitors/PostgreSQL-Monitor.md`
- 读写分离概念：`Documentation/Tutorials/Read-Write-Splitting-Tutorial.md`

## 6. 额外说明

- 新增代码不要补 License 头。
- PG 读写分离专项测试细节已迁移到 `Development/pgreadwritesplit-testing.md`。
