# MaxScale 过滤器模块分析

## 1. 过滤器概述

过滤器（Filter）是 MaxScale 请求处理链中的重要组件，位于 Protocol 和 Router 之间，可以对请求进行预处理、日志记录、修改或拦截。

## 2. 过滤器架构

```
┌─────────────────────────────────────────────────────────────────────┐
│                        过滤器在请求链中的位置                          │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  Client                                                             │
│    │                                                                │
│    ▼                                                                │
│  ┌─────────────┐                                                    │
│  │  Protocol   │  (MariaDBClientConnection)                         │
│  │  Connection │                                                    │
│  └──────┬──────┘                                                    │
│         │ routeQuery()                                               │
│         ▼                                                           │
│  ┌─────────────────────────────────────────────────────────────┐   │
│  │                      Filter Chain                            │   │
│  │  ┌─────────┐    ┌─────────┐    ┌─────────┐    ┌─────────┐   │   │
│  │  │ Filter1 │───▶│ Filter2 │───▶│ Filter3 │───▶│   ...   │   │   │
│  │  │ Session │    │ Session │    │ Session │    │ Session │   │   │
│  │  └─────────┘    └─────────┘    └─────────┘    └─────────┘   │   │
│  └─────────────────────────────────────────────────────────────┘   │
│         │                                                           │
│         ▼                                                           │
│  ┌─────────────┐                                                    │
│  │   Router    │  (RWSplitSession)                                  │
│  │   Session   │                                                    │
│  └──────┬──────┘                                                    │
│         │                                                           │
│         ▼                                                           │
│  ┌─────────────┐                                                    │
│  │   Backend   │                                                    │
│  └─────────────┘                                                    │
│                                                                     │
└─────────────────────────────────────────────────────────────────────┘
```

## 3. 过滤器类型

### 3.1 按功能分类

| 过滤器 | 功能 | 使用场景 |
|--------|------|---------|
| **Cache** | 查询结果缓存 | 缓存频繁查询的结果 |
| **Masking** | 数据脱敏 | 隐藏敏感数据（如信用卡号） |
| **RewriteFilter** | SQL 重写 | 修改 SQL 语句 |
| **RegexFilter** | 正则匹配 | 基于正则路由或修改 |
| **QLAFilter** | 查询日志 | 记录所有查询 |
| **TeeFilter** | 流量复制 | 将流量复制到另一个服务 |
| **Throttle** | 限流 | 限制查询频率 |
| **Maxrows** | 行数限制 | 限制返回行数 |
| **CCRFilter** | 一致性读取 | 保证读写一致性 |
| **HintFilter** | 路由提示 | 添加路由提示 |
| **BinlogFilter** | Binlog 过滤 | 过滤 binlog 事件 |

### 3.2 代码位置

```
server/modules/filter/
├── cache/                  # 查询缓存
├── masking/                # 数据脱敏
├── rewritefilter/          # SQL 重写
├── regexfilter/            # 正则过滤
├── qlafilter/              # 查询日志
├── tee/                    # 流量复制
├── throttle/               # 限流
├── maxrows/                # 行数限制
├── ccrfilter/              # 一致性读取
├── hintfilter/             # 路由提示
├── binlogfilter/           # Binlog 过滤
├── commentfilter/          # 注释过滤
├── ldifilter/              # LDI 过滤
├── namedserverfilter/      # 命名服务器过滤
├── querylogallfilter/      # 全查询日志
├── topnfilter/             # Top N 查询
└── wcar/                   # 写入冲突避免 (企业版)
```

## 4. 过滤器接口

### 4.1 Filter 接口

```cpp
// include/maxscale/filter.hh
class Filter {
public:
    // 创建新的过滤器会话
    virtual std::shared_ptr<FilterSession> newSession(MXS_SESSION* session,
                                                       SERVICE* service) = 0;
    
    // 获取诊断信息
    virtual json_t* diagnostics() const = 0;
    
    // 获取能力标志
    virtual uint64_t getCapabilities() const = 0;
    
    // 获取配置
    virtual mxs::config::Configuration& getConfiguration() = 0;
};
```

### 4.2 FilterSession 接口

```cpp
// include/maxscale/filter.hh
class FilterSession : public mxs::Routable {
public:
    // 设置下游组件
    void setDownstream(mxs::Routable* down);
    
    // 设置上游组件
    void setUpstream(mxs::Routable* up);
    
    // 下行：处理请求（必需实现）
    virtual bool routeQuery(GWBUF&& packet) override;
    
    // 上行：处理响应（必需实现）
    virtual bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down,
                             const mxs::Reply& reply) override;
};
```

## 5. 核心过滤器详解

### 5.1 Cache Filter

**功能**: 缓存查询结果，减少后端数据库压力

**配置示例**:
```ini
[Cache]
type=filter
module=cache
max_size=1GB
max_count=10000
rules=/etc/maxscale/cache_rules.json
```

**工作原理**:
```
┌─────────────┐
│  查询请求    │
└──────┬──────┘
       │
       ▼
┌─────────────┐     ┌─────────┐
│ 解析 SQL    │────▶│ 检查缓存 │
└──────┬──────┘     └────┬────┘
       │                 │
       │ 缓存命中          │ 缓存未命中
       ▼                 ▼
┌─────────────┐     ┌─────────────┐
│ 返回缓存结果 │     │ 发送到后端   │
└─────────────┘     │ 存储结果    │
                    └─────────────┘
```

### 5.2 Masking Filter

**功能**: 对敏感数据进行脱敏处理

**配置示例**:
```ini
[Masking]
type=filter
module=masking
rules=/etc/maxscale/masking_rules.json
```

**规则示例**:
```json
{
    "rules": [
        {
            "table": "customers",
            "column": "credit_card",
            "mask": "partial",
            "match": "(.*)(.{4})",
            "replace": "****-****-****-$2"
        }
    ]
}
```

### 5.3 RewriteFilter

**功能**: 重写 SQL 语句

**使用场景**:
- 修改表名
- 添加 WHERE 条件
- 修改函数调用

**配置示例**:
```ini
[Rewrite]
type=filter
module=rewritefilter
rewrite_rules=/etc/maxscale/rewrite_rules.txt
```

### 5.4 Tee Filter

**功能**: 将流量复制到另一个服务

**使用场景**:
- 数据迁移
- 测试新服务
- 审计

**配置示例**:
```ini
[Tee]
type=filter
module=tee
service=Analytics-Service
match=/^SELECT/
```

### 5.5 CCRFilter (Consistent Critical Read)

**功能**: 保证关键读取的一致性

**工作原理**:
```
写操作 ──▶ 主库
              │
              ▼
         记录 GTID
              │
读操作 ──▶ 从库前等待 GTID 应用
```

## 6. 过滤器链配置

### 6.1 链式配置

```ini
[MyService]
type=service
router=readwritesplit
servers=server1,server2
filters=QLA|Masking|Cache
```

**执行顺序**: QLA → Masking → Cache → Router

### 6.2 多过滤器交互

```
┌─────────────────────────────────────────────────────────────┐
│                      过滤器链数据流                          │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│  下行 (Client → Backend)                                    │
│                                                             │
│  Client ──▶ QLA(日志) ──▶ Masking(脱敏) ──▶ Cache ──▶ Router │
│                                                             │
│  上行 (Backend → Client)                                    │
│                                                             │
│  Router ──▶ Cache ──▶ Masking(脱敏) ──▶ QLA(日志) ──▶ Client │
│                                                             │
└─────────────────────────────────────────────────────────────┘
```

## 7. 过滤器开发要点

### 7.1 创建自定义过滤器

```cpp
#include <maxscale/filter.hh>

class MyFilter : public mxs::Filter {
public:
    std::shared_ptr<mxs::FilterSession> newSession(MXS_SESSION* session,
                                                   SERVICE* service) override;
    json_t* diagnostics() const override;
    uint64_t getCapabilities() const override;
    mxs::config::Configuration& getConfiguration() override;
};

class MyFilterSession : public mxs::FilterSession {
public:
    bool routeQuery(GWBUF&& packet) override {
        // 处理请求
        // ...
        // 传递给下游
        return m_down->routeQuery(std::move(packet));
    }
    
    bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down,
                     const mxs::Reply& reply) override {
        // 处理响应
        // ...
        // 传递给上游
        return m_up->clientReply(std::move(packet), down, reply);
    }
};
```

### 7.2 注意事项

1. **内存管理**: 正确处理 GWBUF 的所有权转移
2. **性能影响**: 过滤器会增加处理延迟
3. **顺序重要**: 过滤器的顺序影响最终结果
4. **错误处理**: 需要正确处理错误情况

## 8. 文件索引

| 文件路径 | 说明 |
|---------|------|
| `include/maxscale/filter.hh` | 过滤器接口定义 |
| `server/core/filter.cc` | 过滤器框架实现 |
| `server/modules/filter/*/` | 各过滤器实现 |
| `Documentation/Filters/*.md` | 过滤器文档 |
