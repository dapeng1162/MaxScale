
# 需求
编写python脚本，从jira.mariadb.org, 提取项目MXS（https://jira.mariadb.org/projects/MXS/issues）的关键issue信息

# 参考
···
from jira import JIRA

  # 连接到 MariaDB Jira
jira = Jira(
    url='https://jira.mariadb.org',
    username='dapeng',
    password='<your-bitbucket-token>',
    cloud=False
)

# 搜索 MDEV 项目的 Open Issues（示例）
jql_query = "project = MXS AND issuetype in (Epic, "New Feature") AND component in (Core, mariadbbackend, mariadbclient, mariadbmon, maxbase, Monitor, pp_pg_query, QueryClassifier, readwritesplit, Router, test) “

for issue in issues:
    print(f"Issue: {issue.key}")
    print(f"Summary: {issue.fields.summary}")
    print(f"Description: {issue.fields.description[:200] if issue.fields.description else 'No description'}...")
    print("-" * 50)
···

# 详细说明
1. 创建目录jira/
2. 提取信息
    Description，Comments, Git Commits，Component/s
3. 为每种Component创建一个目录 jira/${Component}
4. 将每条issue 信息保存到 jira/${Component}/$issue
5. 信息格式：
    ## Description
        Description text
    ## Comments
        all commet
    ## Git Commits
        Git commit ids

6. 开发完成后，需要验证有效，不需要写测试，但需要验证，这是一次性脚本
