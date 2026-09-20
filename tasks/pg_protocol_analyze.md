# 背景
需要实现支持postgresql的读写分离代理， 首先需要分析pg的frontend/backend 协议的实现细节

# 需求
分析pg的文档和源码实现，输出frontend/backend 协议的实现细节，便于后续读写分离的开发

# 详细要求
1. 当前目录/workspaces/postgresql-17.9， 在这个目录下进行分析和查找

2. 首先从网页 https://www.postgresql.org/docs/current/protocol.html 获取相关文档说明， 这个是以目录的形式组织的，需要查看子目录

3. 阅读当前项目的pg代码，- src/backend  ， 分析具体的前后端交互逻辑

4. 相关流程以ascii图的方式记录

5. 考虑读写分离场景的特殊需求，给出具体消息类型做读写分离路由时的注意事项

6. 以md文件的方式输出

# 检查
确保 src/include/libpq/protocol.h 下PqMsg_xxx（xxx为具体消息类型名） 都被分析到了