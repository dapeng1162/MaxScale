跳过已经标注为[Done] 的任务

[Done]任务：优化test_pgrwsplit_rules.cc
   
    1. 测试输入为sql，输出为PgQueryClassifier::QueryType
    2. 结合PgQueryClassifier， 其它依赖通过mock屏蔽
    3. 测试case，包含多种类型的pg sql，以及不同的上下文（比如事务，是否锁master，当前的临时表）等
