跳过已经标注为[Done] 的任务

[Done]任务：优化test_pgrwsplit_rules.cc
   
    1. 测试输入为sql，输出为PgQueryClassifier::QueryType
    2. 结合PgQueryClassifier， 其它依赖通过mock屏蔽
    3. 测试case，包含多种类型的pg sql，以及不同的上下文（比如事务，是否锁master，当前的临时表）等

[Done]任务： Debug

    描述：做集成测试时，mxs起不来
    环境信息：
        运行目录: /workspaces/run/mxs
        mxs 执行文件目录：/workspaces/run/mxs/bin
        lib目录：/workspaces/run/mxs/lib
        配置文件：/workspaces/run/mxs/conf/pg.conf
    问题：
    日志显示：
        2026-03-02 11:29:11   error  : Not a MaxScale module (defined in '/workspaces/run/mxs/lib/libpostgresprotocol.so.1.0.0', module is '/workspaces/run/mxs/lib/libpgreadwritesplit.so.1.0.0'): /workspaces/run/mxs/lib/libpgreadwritesplit.so
    2026-03-02 11:29:11   error  : 'pgreadwritesplit' is not a valid router for service 'rwsplit'
    2026-03-02 11:29:11   alert  : Failed to open or read the MaxScale configuration file. See the error log for details.

    修复测试方式： 修复后，cd /workspaces/run/mxs; bin/maxscale -f conf/pg.conf --nodaemon ; 然后查看日志 /workspaces/run/mxs/log/maxscale.log 是否有error信息


[Done]任务：修复debug assert at /workspaces/maxscale/server/core/backend.cc:53 failed: !in_use()
    详情见日志：/workspaces/run/mxs/log/maxscale.log
    排查建议：通过日志和代码定位，必要时加日志或者gdb
    复现方式：
        通过psql 或者 编写一个c++测试文件调用libpq建连即可复现，环境信息见 Development/pgreadwritesplit-testing.md
    修复说明：
        当配置开启 master_accept_reads 时，select_slave() 可能返回 master（当没有可用 slave 时）。
        init() 中先连接 master，然后 select_slave() 返回 master，最后又调用 prepare_backend(m_current_slave)
        导致对同一个 backend 两次调用 connect()，触发 assert。
        修复：在 pgrwsplitsession.cc:76 添加 in_use() 检查，避免重复连接。


[Done]任务：增加集成测试时，maxscale的状态探测手段
    背景：
        做集成测试时常常需要看看maxscale的内部状态信息，比如它判定的后端节点状态信息等

    详细要求：
    1. 阅读 Documentation/REST-API 目录下的文档，获得各资源状态的获取方法
    2. 测试并验证相关方法，可能需要修改配置文件增加admin端口，当前的配置使用的是默认密码
    3. 总结验证方法写入独立开发文档（如 Development/pgreadwritesplit-testing.md）

    验证方法总结：
    - MaxScale REST API默认端口: 8989
    - 默认用户: admin
    - 默认密码: mariadb
    - 使用curl测试: curl -u admin:mariadb http://127.0.0.1:8989/v1/servers
    - 常用端点:
      - /v1/servers - 获取所有后端服务器状态
      - /v1/services - 获取所有服务状态
      - /v1/monitors - 获取所有监控模块状态
      - /v1/maxscale - 获取MaxScale全局状态
    - 配置文件需添加: admin_port=8989 和 admin_auth=true

[Done]任务：添加API，通过API提供插桩的能力
    背景：集成测试时为了方便模拟特定外部行为的产生，有时需要利用插桩机制
    需求：
    1. 通过API添加插桩开关， 比如knob_xxx=on, 然后代码里对应的行为就可以被打开（相关代码会有宏控制，只在DEBUG编译场景下生效）
    2. 编写文档记录如何通过这个插桩机制开发的事例

    实现内容：
    1. 创建了 instrumentation API 模块:
       - include/maxscale/instrumentation.hh - 头文件定义
       - server/core/instrumentation.cc - 实现文件
       - server/core/resource.cc - REST API 端点
    2. 支持三种值类型: bool, int64, string
    3. API 端点:
       - GET /v1/maxscale/debug/knobs - 获取所有 knobs
       - GET /v1/maxscale/debug/knobs/:name - 获取特定 knob
       - PUT /v1/maxscale/debug/knobs/:name - 设置 knob 值
       - DELETE /v1/maxscale/debug/knobs/:name - 删除 knob
    4. 文档: memory/instrumentation_api.md

    使用示例:
    ```bash
    # 设置 bool knob
    curl -u admin:mariadb -X PUT http://127.0.0.1:8989/v1/maxscale/debug/knobs/test \
      -H "Content-Type: application/json" -d '{"value": true}'

    # 设置 int knob
    curl -u admin:mariadb -X PUT http://127.0.0.1:8989/v1/maxscale/debug/knobs/delay \
      -H "Content-Type: application/json" -d '{"value": 5000}'

    # 设置 string knob
    curl -u admin:mariadb -X PUT http://127.0.0.1:8989/v1/maxscale/debug/knobs/mode \
      -H "Content-Type: application/json" -d '{"value": "force_slave"}'
    ```

    代码中使用:
    ```cpp
    #ifdef SS_DEBUG
        auto* inst = maxscale::Instrumentation::get();
        if (inst->get_bool("test", false)) { /* ... */ }
        int delay = inst->get_int("delay", 0);
        std::string mode = inst->get_string("mode", "normal");
    #endif
    ```

[Done]任务：调整pgreadwriteplit 负载均衡算法
    1. 删除LEAST_GLOBAL_CONNECTIONS， LEAST_BEHIND_MASTER， ADAPTIVE_ROUTING 这三种均衡方式
    2. 增加LEAST_ROUTER_CONNECTIONS 这种方式
    3. 参考server/modules/routing/readwritesplit/readwritesplit.hh 中 select_criteria_t slave_selection_criteria;和BackendSelectFunction backend_select_fct; 的路由方式选择的代码组织方式优化当前的实现


任务：优化pgreadwriteplit 的explain_last_route()
    说明：
    1. log_decision 过于杂乱需要收敛到determine_route_target和 select_backend中
    2. 定义一个ExplainCtx的RAII类，本次请求的路由决策信息先保存在ExplainCtx中，析构时转移到m_decision_log （命名可以改一个更好的），ExplainCtx在routeQuery中定义
    3. 为pgrwsplitsession添加一个简单解析器， 当收到 explain last_route;这个特殊query时，调用explain_last_route，直接返回结果（按照postgresql的协议），这个简单解析器要实现的极致高效，先做简单的token解析，然后判断是否为explain_last_route， 要能够出来空格，以及大小写不敏感；当简单解析器发现不是explain last_route时在走原来的QC和路由流程；
    
    补充：
    1. pg协议的细节参考 docs/postgres/pg_protocol_analysis.md， 和网页https://www.postgresql.org/docs/current/protocol-message-formats.html，序列化代码可以参考/workspaces/postgresql-17.9/src/backend/tcop 或者/workspaces/postgresql-17.9/src/backend/libpq，如何当前有现成的用现成的；
    2. 测试需要包含，读，写，DDL
    3. 判断是否为 explain last_route， 只针对SimpleQuery(pg::QUERY)
