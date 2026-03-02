跳过已经标注为[Done] 的任务

[Done]任务：优化test_pgrwsplit_rules.cc
   
    1. 测试输入为sql，输出为PgQueryClassifier::QueryType
    2. 结合PgQueryClassifier， 其它依赖通过mock屏蔽
    3. 测试case，包含多种类型的pg sql，以及不同的上下文（比如事务，是否锁master，当前的临时表）等

任务： Debug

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