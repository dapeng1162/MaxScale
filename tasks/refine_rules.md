# 任务：优化pgreadwritesplit的rules

1. 增加一个final decision的能力，当上级rule决定了final，那么后面的rule就可以pass掉
2. 考虑LockToMasterRule的优先级最高， 当它决定要lock是就是final
3. 其次是TemporaryTableRule，统一有temp table时必须路由到主库，也是final
4. 接着是TransactionStateRule
5. RuleChain::RuleChain()写上注释，顺序不能调整，以及上述决策逻辑
6. 编写各rule的单元测试，以及组合测试