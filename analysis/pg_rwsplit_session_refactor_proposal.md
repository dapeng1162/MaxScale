# PgRWSplitSession 设计 Review 与重构提案

## 一、当前状况诊断

| 指标 | 数值 | 评估 |
|---|---|---|
| 头文件行数 | 323 | 🔴 偏大 |
| 实现文件行数 | 1,319 | 🔴 过大 |
| 成员函数 | ~41 个 | 🔴 过多 |
| 成员变量/数据结构 | ~30+ | 🔴 过多 |
| 职责域 | 12+ | 🔴 God Class |

### 当前承担的 12 个职责域

1. **路由核心** — 简单查询、扩展查询、后端选择
2. **扩展查询协议状态机** — PIN、Stmt/Portal 映射
3. **PS 缓存与自动重放** — `m_ps_cache`、`m_replay_states`
4. **会话命令广播与重放** — `SessionCommand`、广播、排队
5. **错误处理与主库故障转移** — `handleError`、`handle_master_failure`
6. **后端连接管理** — `m_backends`、`open_connections`、`prepare_backend`
7. **事务状态跟踪** — `m_trx_tracker`、`update_trx_state_from_response`
8. **查询分类** — `m_query_classifier`、`resolve_route`
9. **临时表生命周期** — `m_tmp_table_names`、`track_temporary_table_lifecycle`
10. **统计计数** — `update_statistics`、`m_session_timer`、`m_session_queries`
11. **Explain 路由决策日志** — `m_decision_log`、`explain_last_route`
12. **配置访问** — `m_config`

**核心问题：违反单一职责原则（SRP）。** 任何一个职责变更都可能导致整个类被修改，增加回归风险。

---

## 二、可应用的设计模式

| 模式 | 应用场景 | 当前状态 |
|---|---|---|
| **Strategy** | 简单查询路由 vs 扩展查询路由 | 已隐含（`route_simple_query` / `route_extended_query`），但未抽象为接口 |
| **State** | 扩展查询协议状态流转（IDLE → IN_EXTENDED_QUERY） | 用 `enum + switch` 手工实现，状态行为集中在 `route_extended_query` 大 switch 中 |
| **Command** | 会话命令的广播、排队、历史重放 | 已有 `SessionCommand` 结构，但执行逻辑散落在 `route_session_write` / `clientReply` / `route_stored_query` |
| **Facade** | `PgRWSplitSession` 作为统一入口 | 已经是 Facade，但内部子系统未分离 |
| **Mediator** | 子系统间协调（路由器 ↔ PS 缓存 ↔ 后端管理器） | 未抽象，直接通过成员变量耦合 |
| **Visitor** | 处理不同协议消息（PARSE/BIND/EXECUTE…） | `route_extended_query` 中 200+ 行的 `switch`，是 Visitor 的典型替换目标 |

---

## 三、重构方案（渐进式）

### Phase 1：提取后端管理器（BackendManager）

最独立、最安全的提取。后端管理与其他职责耦合最浅。

```cpp
class BackendManager
{
public:
    void initialize(const mxs::Endpoints& endpoints);
    PgBackend* select_master() const;
    PgBackend* select_slave() const;
    PgBackend* select_backend(uint8_t target, ExplainCtx& ctx) const;
    PgBackend* get_by_endpoint(mxs::Endpoint* ep);
    bool prepare(PgBackend* backend);
    void open_all();
    void close(PgBackend* backend);

    PgBackend* current_master() const;
    void set_current_master(PgBackend* backend);

    const PPgBackends& all() const { return m_raw_backends; }

private:
    PgBackends  m_backends;
    PPgBackends m_raw_backends;
    PgBackend*  m_current_master = nullptr;
};
```

**PgRWSplitSession 中替换为：**
```cpp
std::unique_ptr<BackendManager> m_backend_mgr;
```

---

### Phase 2：提取扩展查询状态机（ExtQueryStateMachine）

将 `ExtQueryState`、`m_stmt_backends`、`m_portal_backends`、以及 `route_extended_query` 中的状态行为抽取出来。

```cpp
class ExtQueryStateMachine
{
public:
    enum class State { IDLE, IN_EXTENDED_QUERY };

    PgBackend* route_parse(GWBUF& packet, ...);   // 返回目标后端
    PgBackend* route_bind(GWBUF& packet, ...);
    PgBackend* route_execute(GWBUF& packet, ...);
    PgBackend* route_describe(GWBUF& packet, ...);
    PgBackend* route_close(GWBUF& packet, ...);
    PgBackend* route_flush(GWBUF& packet, ...);
    PgBackend* route_sync(GWBUF& packet, ...);

    void on_batch_complete();  // ReadyForQuery received
    void clear();

    // Stmt/Portal mapping
    PgBackend* get_stmt_backend(const std::string& name) const;
    PgBackend* get_portal_backend(const std::string& name) const;
    void record_stmt(const std::string& name, PgBackend* backend);
    void record_portal(const std::string& name, PgBackend* backend);
    void remove_stmt(const std::string& name);
    void remove_portal(const std::string& name);

private:
    State m_state = State::IDLE;
    PgBackend* m_pinned_backend = nullptr;
    std::unordered_map<std::string, PgBackend*> m_stmt_backends;
    std::unordered_map<std::string, PgBackend*> m_portal_backends;
};
```

**关键改进：** `route_extended_query` 中 200+ 行的 `switch` 被拆分为 7 个独立方法，每个方法只处理一种消息类型的状态逻辑。

---

### Phase 3：提取 PS 缓存管理器（PsCacheManager）

```cpp
class PsCacheManager
{
public:
    void cache_parse(const std::string& stmt_name, const GWBUF& packet,
                     uint32_t query_type, uint8_t target);
    void cache_bind(const std::string& portal_name, const std::string& stmt_name,
                    const GWBUF& packet);

    bool replay_parse_if_needed(const std::string& stmt_name, PgBackend* target_backend,
                                std::function<void(PgBackend*)> send_fn);
    bool replay_bind_if_needed(const std::string& portal_name, PgBackend* target_backend,
                               std::function<void(PgBackend*)> send_fn);

    bool suppress_response(PgBackend* backend, uint8_t cmd);
    void remove_stmt(const std::string& stmt_name);
    void remove_portal(const std::string& portal_name);
    void clear();

private:
    struct PsCacheEntry { GWBUF parse_packet; uint32_t query_type; uint8_t target; };
    struct PortalCacheEntry { std::string stmt_name; GWBUF bind_packet; };
    struct ReplayState { int pending_parse = 0; int pending_bind = 0; };

    std::unordered_map<std::string, PsCacheEntry> m_ps_cache;
    std::unordered_map<std::string, PortalCacheEntry> m_portal_cache;
    std::unordered_map<PgBackend*, ReplayState> m_replay_states;
};
```

---

### Phase 4：提取会话命令管理器（SessionCommandManager）

```cpp
class SessionCommandManager
{
public:
    bool is_active() const;
    void enqueue(GWBUF&& packet);
    bool start_broadcast(GWBUF&& buffer, const PPgBackends& backends, PgBackend* replier);
    void on_response(PgBackend* backend, const mxs::Reply& reply);
    void replay_history_to(PgBackend* backend,
                           std::function<bool(GWBUF&&, PgBackend*)> send_fn);
    bool route_stored(std::function<bool(GWBUF&&)> route_fn);
    void clear();

private:
    struct SessionCommand {
        std::string sql;
        uint32_t query_type;
        uint8_t pg_command;
        int expected_responses = 0;
        PgBackend* replier = nullptr;
    };
    static constexpr size_t MAX_HISTORY = 50;
    std::optional<SessionCommand> m_current;
    std::vector<SessionCommand> m_history;
    std::deque<GWBUF> m_queue;
};
```

---

### Phase 5：应用 Visitor 模式重构扩展查询路由

将 `route_extended_query` 的 `switch` 替换为 Visitor：

```cpp
class ExtQueryRouter
{
public:
    virtual ~ExtQueryRouter() = default;
    virtual PgBackend* route_parse(GWBUF& packet, ExtQueryStateMachine& sm) = 0;
    virtual PgBackend* route_bind(GWBUF& packet, ExtQueryStateMachine& sm) = 0;
    virtual PgBackend* route_execute(GWBUF& packet, ExtQueryStateMachine& sm) = 0;
    // ...
};

class DefaultExtQueryRouter : public ExtQueryRouter
{
public:
    PgBackend* route_parse(GWBUF& packet, ExtQueryStateMachine& sm) override;
    // ...
};
```

**收益：** 新增协议消息类型时，只需添加 Visitor 方法，不修改 `route_extended_query` 主干。

---

## 四、重构后的类结构（目标）

```
PgRWSplitSession  (Facade / Mediator, ~300 行)
├── BackendManager        (后端管理)
├── ExtQueryStateMachine  (扩展查询状态 + Visitor 分发)
├── PsCacheManager        (PS 缓存 + 自动重放)
├── SessionCommandManager (会话命令广播 + 排队)
├── PgTrxTracker          (已有，保持)
└── PgQueryClassifier     (已有，保持)
```

**重构后预期：**
- `PgRWSplitSession` 头文件：~150 行
- 各子系统头文件：~80-120 行
- 每个类职责单一，测试可以独立进行

---

## 五、实施优先级建议

| 优先级 | 提取目标 | 难度 | 收益 |
|---|---|---|---|
| P0 | **BackendManager** | 低 | 后端管理逻辑最独立，耦合最少 |
| P1 | **ExtQueryStateMachine** | 中 | 解决最大代码块（`route_extended_query` 300+ 行）|
| P2 | **PsCacheManager** | 中 | 新功能，代码相对隔离 |
| P3 | **SessionCommandManager** | 中高 | 与 `clientReply` 交互多，需要小心 |
| P4 | **Visitor 重构** | 高 | 架构级改进，可放到最后 |

---

## 六、一个立即可做的小改进

**头文件中用 `struct` 分组代替注释分隔：**

当前：
```cpp
    // Connection state
    PgRWSplit*       m_router;
    PgBackends       m_backends;
    // ...
    // State tracking
    PgTrxTracker     m_trx_tracker;
    // ...
```

改进：
```cpp
    struct ConnectionState {
        PgRWSplit*  router;
        PgBackends  backends;
        PPgBackends raw_backends;
        PgBackend*  current_master = nullptr;
    } m_conn;

    struct RoutingState {
        bool locked_to_master = false;
        std::unordered_set<std::string> tmp_table_names;
        bool enable_explain_route = false;
        std::string lock_reason;
        uint8_t last_target = TARGET_UNDEFINED;
        PgBackend* last_backend = nullptr;
    } m_route;
```

**收益：** 明确的数据分组，便于后续提取为独立类；构造函数初始化更清晰。

---

## 七、总结

`PgRWSplitSession` 是一个典型的 **God Class**。最务实的路径是：

1. **短期**：成员变量 `struct` 分组，提升可读性
2. **中期**：按优先级 P0→P2 逐步提取子系统类
3. **长期**：引入 Visitor 模式彻底解耦扩展查询协议处理

**每次提取后必须验证：**
- `make -j8 pgreadwritesplit` 编译通过
- `ctest -R 'pg_rwsplit|pgreadwritesplit' --output-on-failure` 全部通过

---

*Review Date: 2026-05-06*
*Current Commit: 5b353e232d*
