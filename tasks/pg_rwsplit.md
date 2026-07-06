# 背景
当前maxscale已经支持了postgresql的协议（包括认证）, 但缺少对pg读写分离的支持

# 需求
创建支持postgresql的 routing模块，aka pgreadwritesplit

# 详细要求
1. 支持读写分离的基础功能，不需要实现casual_reads, optimistic_trx等高级功能

2. 读写分离的核心逻辑分成两大部分：
    a. 逻辑决策,
    b. 执行和协议处理

3. 路由决策分成两大部分，使得逻辑清晰且便于诊断：
    a. 逻辑计划， 根据请求上下文，当前sql信息作决策，比如考虑，sql是读还是写，事务状态，临时表等根据上下文信息就能得出的判断，最终产出为mariadb::QueryClassifier::TARGET_xxx
    b. 物理执行计划， 考虑后代节点的状态，复制状态，负载等线上环境信息才能得出的判断，最终产出为RWBackend（或者它的子类）即具体某个后端连接实体

    整个路由决策链条比较长，希望能够以链式组织，比如以rules的方式实现，每个rule为一个固定的规则，输入为上一跳输出的备选节点，环境信息，本rule的context，输出为筛除掉之后剩余的节点，并保留rule之间传递信息的管道；
    增加explan的能力，显示整个的决策逻辑，即每个rule做出了怎样的决策，原因是什么

4. Extend Query， 分别考虑 客户端一次把P/B/E/S 命令一次全发 和 一次parse 多次excute的场景：
    a. lazy parse, 记录P， 当需要往某个节点转发时，再往这个节点转发P, 
    b. lazy bind， 跟Execute一起执行
    c. Sync ,广播到所有execute过的节点

5. 参考当前mysql读写分离的实现，但要考虑pg协议交互逻辑的不同

6. 代码编写阶段分步实现，每一步，都给出代码预览，人工确认之后，然后编译通过且对应的单元测试通过，再进行下一步，步骤的划分参考如下
    1. 先实现一个简单的转发框架，固定转发到到master 
    2. 实现rule
    3. 实现核心读写分离逻辑
    4. 实现其他部分
    如果有可能尽量拆细一点，避免一次实现太多代码导致，调试需求过大

7. 除了编写router相关代码，也考虑优化一下core部分的代码，比如class Reply是对协议状态判断的核心组件，它只考虑了mysql协议，需要优化：尽量合并同类需求，同时又要满足不同需求和代码隔离的需要

8. pg的读写分离实现尽量和mysql的隔离， 有公共方法可以抽成公共的就抽成公共的， 需要平衡不同router逻辑的隔离和公共代码共用，隔离优先，同时减少维护代价

# 测试要求
1. 需要包含单元测试和集成测试

# 参考
1. mxs 核心模块的分析 docs/analysis/mxs_core_framework.md
2. 当前mysql读写分离的分析 docs/analysis/mysql_rwsplit_analysis.md
3. pg协议的实现分析docs/postgres/pg_protocol_analysis.md，内部源码的是相对地址，实际位置为/workspaces/postgresql-17.9
4. pg协议的实现也可以参考当前 server/modules/protocol/Postgres
5. 当前mysql路由决策信息可以参考 QueryClassifier::update_route_info， RWSplitSession::resolve_route,QueryClassifier::get_route_target, Parser::get_query_info
