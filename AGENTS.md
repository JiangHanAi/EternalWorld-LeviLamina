# 《江湖世界》协作约定

## 接手前先只读核对

1. 查看[当前阶段](CURRENT_STATUS.md)、[任务索引](TODO.md)、[交接记录](docs/HANDOFF.md)及目标 Issue。核对远端 `main`、相关 PR 的基线和最新提交、对应 Actions 的事件与结论。聊天记录中的提交号只用来定位历史。
2. 查看本地 `git status -sb`、`git branch -vv` 和已有改动。保留他人工作，遇到未知提交先比较差异。不得重置、强推或覆盖正在使用的分支。
3. 每个任务指定一个写入者。认领时在对应 Issue 或草稿 PR 标明范围、分支和基线。旧会话还在写或未交接时，只读比较。独立任务用不同短分支和工作目录，涉及相同文件时先约定修改顺序。
4. 从最新主线建分支，命名和提交格式见[贡献指南](CONTRIBUTING.md)。提交前再核对远端分支头，发现并发改动时保留本地修改并说明差异。合并前确认目标仍是本次审阅的提交。

## 修改边界

| 改动 | 先检查 |
|---|---|
| Host、SDK | [Host](host/JiangHuWorldHost) 负责加载和原生事件。跨模块仅走 [EternalSDK](sdk/JiangHuWorldSDK)，保留 C ABI 前缀、表长、能力位、线程及撤权检查 |
| 业务与资产 | [业务模块](modules) 各自维护领域逻辑。身份来自认证会话，余额、授权和资产回执由 Core 管理。重放原单不得重复发奖 |
| 存储 | [编号迁移](migrations)和嵌入 SQL 保持逐字节一致。验证回滚、备份还原、重放和重开 |
| 配置与产物 | 常规配置只默认启用 Core，`validatedAssets` 保持关闭。隔离验证包不能与常规 DLL 混装 |

## 按改动核验

- 文档和配置先运行 `python -B tools/sync_docs.py`。版本或清单变更时才用 `--write` 同步生成区，随后审阅差异。暂存后执行 `git diff --cached --check` 和 PowerShell 7 的 `./tools/Test-PublicTree.ps1 -Staged`。
- 数据结构变化另跑 `python -B tools/test_migrations.py`。原生改动按[构建指南](BUILD.md)和[测试分类](TESTING.md)验证。新套件登记在 [test-suites.json](tools/test-suites.json)。
- 使用已有结果时核对实际构建提交、相关文件、工具链、产物摘要与验证范围。可复用的同批构建无需重复执行。不能用别的提交或未产出包的检查替当前候选背书。
- 分别记录自动检查、真实 BDS 启停、双人联机及未执行项。双人验收需同一批隔离包、全新测试实例、两名真实认证玩家和[脱敏证据](docs/ISOLATED_RELEASE_EVIDENCE.md)。条件缺失就明确写出，保留任务开放。
- 仓库维护不涉及正式服、生产配置、发布标签或 Release。这些操作需单独授权。不要上传玩家身份、原始日志、数据库、世界、密钥或服务端程序。

## 交接

在 Issue 或 PR 写清本次改动、分支及提交、已执行检查和链接、未覆盖风险、下一步与写入者是否已退出。没有满足验收条件时用 `Refs #编号` 关联任务。仅在满足全部条件后关闭 Issue。
