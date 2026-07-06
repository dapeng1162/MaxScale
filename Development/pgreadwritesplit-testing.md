# pgreadwritesplit Testing Guide

本文档集中维护 PostgreSQL `pgreadwritesplit` 相关的测试环境、验证流程和排查入口。主代理指南只引用这里，不再重复展开细节。

## 1. 适用范围

以下改动至少应参考本文档：

- `server/modules/routing/pgreadwritesplit/`
- `system-test/pg_rwsplit_*`
- 与 PostgreSQL 路由决策、查询分类、协议协作强相关的代码

## 2. 测试环境

### 2.1 MaxScale

| 项目 | 值 |
| --- | --- |
| 运行目录 | `/workspaces/run/mxs` |
| 配置文件 | `/workspaces/run/mxs/conf/pg.conf` |
| 二进制 | `/workspaces/run/mxs/bin/maxscale` |
| 日志 | `/workspaces/run/mxs/log/maxscale.log` |
| PG 代理端口 | `4008` |
| REST API 端口 | `8989` |

### 2.2 PostgreSQL

| 项目 | 值 |
| --- | --- |
| 基础目录 | `/workspaces/run/pg` |
| 二进制目录 | `/workspaces/run/pg/bin` |
| 主库 | `127.0.0.1:5432` |
| 从库 | `127.0.0.1:5433` |
| 测试账号 | `test` |
| 密码 | `test` |
| 测试数据库 | `test` |

## 3. 必做验证

### 3.1 编译

优先使用全量构建与安装：

```bash
make -j8 -C .build
make install -C .build
```

如果全量构建因无关问题失败，可只编译相关目标并复制产物：

```bash
make -j8 -C .build pgreadwritesplit postgresprotocol maxscale-common
cp /workspaces/maxscale/.build/server/modules/routing/pgreadwritesplit/libpgreadwritesplit.so* /workspaces/run/mxs/lib/
cp /workspaces/maxscale/.build/server/modules/protocol/Postgres/libpostgresprotocol.so* /workspaces/run/mxs/lib/
```

### 3.2 单元测试

至少运行以下测试：

```bash
make -j8 -C .build \
  test_pgrwsplit_rules \
  test_pgqueryclassifier \
  test_pgtrxtracker \
  test_backend_selection \
  test_tokenparser

ctest --test-dir .build -R "pgrwsplit_rules|pgqueryclassifier|pgtrxtracker|backend_selection|tokenparser" -V
```

常用测试目标：

- `test_pgqueryclassifier`
- `test_pgrwsplit_rules`
- `test_pgtrxtracker`
- `test_backend_selection`
- `test_tokenparser`

### 3.3 集成测试

修改 `pgreadwritesplit` 后，必须运行 `pg_rwsplit_basic`：

```bash
pg_isready -h 127.0.0.1 -p 5432
pg_isready -h 127.0.0.1 -p 5433

ps -C maxscale -o pid=,args=
kill <PID>   # 如已有旧进程

cd /workspaces/run/mxs
./bin/maxscale -f conf/pg.conf --nodaemon > /tmp/maxscale.log 2>&1 &
sleep 3

ps -C maxscale -o pid=,args=
pg_isready -h 127.0.0.1 -p 4008

ctest --test-dir /workspaces/maxscale/.build -R pg_rwsplit_basic -V
```

结果说明：

- `Test 1-3`、`Test 5-6` 通过，说明核心读写分离能力正常。
- `Test 4` 可能因主从复制同步环境问题失败，不一定代表代码回归。

### 3.4 其他常用 PostgreSQL 测试

```bash
ctest --test-dir /workspaces/maxscale/.build -R "pg_rwsplit_explain_last_route|pg_rwsplit_master_failure" -V
ctest --test-dir /workspaces/maxscale/.build -R "pgreadwritesplit_rules|pgqueryclassifier|pgtrxtracker" -V
```

### 3.5 手工验证

```bash
psql -h 127.0.0.1 -p 4008 -U test -d test

SELECT pg_is_in_recovery();
CREATE TABLE test_tbl(id int);
INSERT INTO test_tbl VALUES (1);
SELECT * FROM test_tbl;
DROP TABLE test_tbl;
```

可配合 `maxctrl` 或 REST API 查看状态：

```bash
maxctrl list servers
maxctrl list services
maxctrl show service pg-service
curl -u admin:mariadb http://127.0.0.1:8989/v1/servers
curl -u admin:mariadb http://127.0.0.1:8989/v1/services
```

## 4. 常见排查点

- MaxScale 启动失败：先看 `/workspaces/run/mxs/log/maxscale.log`
- 模块未生效：确认 `.build` 产物已经复制到 `/workspaces/run/mxs/lib/`
- 协议或路由异常：结合 `docs/postgres/pg_protocol_analysis.md` 与 `docs/postgres/pg_rwsplit_implementation_guide.md` 排查
