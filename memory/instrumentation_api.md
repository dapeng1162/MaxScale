# MaxScale Instrumentation API 使用指南

## 概述

Instrumentation API 提供了一套通过 REST API 控制插桩开关的机制，用于在集成测试中模拟特定外部行为。这些 API 只在 DEBUG 编译场景下可用。

支持的值类型：
- **bool**: 布尔开关（true/false）
- **int**: 整数值（64位有符号整数）
- **string**: 字符串值

## API 端点

### 1. 获取所有 Knobs

```bash
GET /v1/maxscale/debug/knobs
```

**示例:**
```bash
curl -u admin:mariadb http://127.0.0.1:8989/v1/maxscale/debug/knobs
```

**响应示例:**
```json
{
  "data": [
    {
      "id": "test_bool",
      "type": "knobs",
      "attributes": {
        "name": "test_bool",
        "value": true,
        "value_type": "bool"
      }
    },
    {
      "id": "test_int",
      "type": "knobs",
      "attributes": {
        "name": "test_int",
        "value": 42,
        "value_type": "int"
      }
    },
    {
      "id": "test_string",
      "type": "knobs",
      "attributes": {
        "name": "test_string",
        "value": "hello",
        "value_type": "string"
      }
    }
  ],
  "links": {
    "self": "http://127.0.0.1:8989/v1/maxscale/debug/knobs/"
  }
}
```

### 2. 获取特定 Knob

```bash
GET /v1/maxscale/debug/knobs/:knob_name
```

**示例:**
```bash
curl -u admin:mariadb http://127.0.0.1:8989/v1/maxscale/debug/knobs/test_int
```

### 3. 设置 Knob 值

```bash
PUT /v1/maxscale/debug/knobs/:knob_name
Content-Type: application/json

{ "value": bool|int|string }
```

**示例:**
```bash
# 设置 bool 值
curl -u admin:mariadb -X PUT \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/simulate_failure \
  -H "Content-Type: application/json" \
  -d '{"value": true}'

# 设置 int 值
curl -u admin:mariadb -X PUT \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/delay_ms \
  -H "Content-Type: application/json" \
  -d '{"value": 5000}'

# 设置 string 值
curl -u admin:mariadb -X PUT \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/routing_mode \
  -H "Content-Type: application/json" \
  -d '{"value": "force_slave"}'
```

### 4. 删除 Knob

```bash
DELETE /v1/maxscale/debug/knobs/:knob_name
```

**示例:**
```bash
curl -u admin:mariadb -X DELETE \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/test_knob
```

## 在代码中使用 Knob

### 1. 包含头文件

```cpp
#ifdef SS_DEBUG
#include <maxscale/instrumentation.hh>
#endif
```

### 2. 基础用法

```cpp
void my_function()
{
    // 正常业务逻辑

#ifdef SS_DEBUG
    auto* inst = maxscale::Instrumentation::get();

    // 检查 bool 类型的 knob
    if (inst->get_bool("simulate_failure", false)) {
        MXS_WARNING("Knob 'simulate_failure' is enabled");
        // 执行测试特定的行为
        return;
    }

    // 获取 int 类型的 knob
    int delay_ms = inst->get_int("delay_ms", 0);
    if (delay_ms > 0) {
        MXS_WARNING("Adding %d ms delay due to knob", delay_ms);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }

    // 获取 string 类型的 knob
    std::string mode = inst->get_string("routing_mode", "normal");
    if (mode == "force_slave") {
        MXS_WARNING("Routing mode forced to slave");
        route_to_slave();
        return;
    }
#endif

    // 正常业务逻辑
}
```

### 3. 完整示例

```cpp
// 在 pgreadwritesplit 模块中使用 knob
bool PgRWSplitSession::routeQuery(GWBUF* pPacket)
{
#ifdef SS_DEBUG
    auto* inst = maxscale::Instrumentation::get();

    // Bool knob: 模拟主库故障
    if (inst->get_bool("simulate_master_failure", false)) {
        MXS_WARNING("Knob 'simulate_master_failure' is enabled - rejecting write query");
        return reply_with_error(pPacket, "Primary server is unavailable");
    }

    // Int knob: 添加延迟模拟慢查询
    int delay_ms = inst->get_int("simulate_slow_query_ms", 0);
    if (delay_ms > 0) {
        MXS_WARNING("Knob 'simulate_slow_query_ms' is set to %d ms - adding delay", delay_ms);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }

    // String knob: 强制路由模式
    std::string routing_mode = inst->get_string("force_routing_mode", "auto");
    if (routing_mode == "master_only") {
        return route_to_master(pPacket);
    } else if (routing_mode == "slave_only") {
        return route_to_slave(pPacket);
    }
#endif

    // 正常路由逻辑
    auto query_type = classify_query(pPacket);
    if (query_type == QueryType::WRITE) {
        return route_to_master(pPacket);
    } else {
        return route_to_slave(pPacket);
    }
}
```

## 完整开发示例

### 场景：测试不同延迟下的查询性能

**步骤 1: 在代码中添加 knob 检查点**

```cpp
// server/modules/routing/pgreadwritesplit/pgrwsplitsession.cc

#ifdef SS_DEBUG
#include <maxscale/instrumentation.hh>
#endif

bool PgRWSplitSession::execute_query(GWBUF* pPacket)
{
#ifdef SS_DEBUG
    auto* inst = maxscale::Instrumentation::get();

    // Int knob: 模拟网络延迟
    int network_delay_ms = inst->get_int("network_delay_ms", 0);
    if (network_delay_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(network_delay_ms));
    }

    // String knob: 模拟不同的后端响应
    std::string backend_response = inst->get_string("backend_response", "normal");
    if (backend_response == "slow") {
        // 模拟慢查询场景
        std::this_thread::sleep_for(std::chrono::seconds(5));
    } else if (backend_response == "error") {
        // 模拟错误响应
        return reply_with_error(pPacket, "Simulated backend error");
    }
#endif

    // 正常执行
    return forward_to_backend(pPacket);
}
```

**步骤 2: 编写测试脚本**

```bash
#!/bin/bash
# test_performance.sh

echo "测试不同延迟下的查询性能..."

# 测试 0ms 延迟
echo "=== 测试 0ms 延迟 ==="
curl -s -u admin:mariadb -X PUT \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/network_delay_ms \
  -H "Content-Type: application/json" \
  -d '{"value": 0}'

time psql -h 127.0.0.1 -p 4000 -U test -c "SELECT * FROM test_table LIMIT 10" > /dev/null

# 测试 100ms 延迟
echo -e "\n=== 测试 100ms 延迟 ==="
curl -s -u admin:mariadb -X PUT \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/network_delay_ms \
  -H "Content-Type: application/json" \
  -d '{"value": 100}'

time psql -h 127.0.0.1 -p 4000 -U test -c "SELECT * FROM test_table LIMIT 10" > /dev/null

# 测试 500ms 延迟
echo -e "\n=== 测试 500ms 延迟 ==="
curl -s -u admin:mariadb -X PUT \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/network_delay_ms \
  -H "Content-Type: application/json" \
  -d '{"value": 500}'

time psql -h 127.0.0.1 -p 4000 -U test -c "SELECT * FROM test_table LIMIT 10" > /dev/null

# 清理
curl -s -u admin:mariadb -X DELETE \
  http://127.0.0.1:8989/v1/maxscale/debug/knobs/network_delay_ms

echo -e "\n测试完成"
```

## 注意事项

1. **只在 DEBUG 构建中可用**: 所有 instrumentation 代码必须用 `#ifdef SS_DEBUG` 包裹
2. **性能考虑**: 即使在 DEBUG 构建中，knob 检查也会有一定的性能开销，不要在性能关键路径上过度使用
3. **命名约定**: 建议使用模块前缀，如 `pg_` 表示 pgreadwritesplit 模块，`mariadb_` 表示 mariadb 模块
4. **类型安全**: 使用 get_bool/get_int/get_string 时会自动处理类型不匹配的情况，返回默认值
5. **安全性**: 这些 API 需要管理员权限（admin:mariadb），不要用于生产环境

## 测试流程建议

```
1. 设计测试场景
      ↓
2. 在代码中添加对应的 knob 检查点
      ↓
3. 编译 DEBUG 版本的 MaxScale
      ↓
4. 通过 API 设置 knob 值
      ↓
5. 执行测试
      ↓
6. 验证行为是否符合预期
      ↓
7. 通过 API 删除或修改 knob
      ↓
8. 检查日志确认 knob 行为
```
