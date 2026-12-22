# 开发交接

先看[当前状态](../CURRENT_STATUS.md)、[任务索引](../TODO.md)和 [AI 协作规则](../AGENTS.md)。[PR #27](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/27) 已合入主线（10b8fe0），[Windows #71](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848) 全部通过；安装预设、入口与返回、宅地预览和新手四站已交付源码。下一步按[当前测试报告](../TEST_REPORT.md)核对同一候选的新隔离服与真实客户端。新任务从最新 main 开始。接续已有工作时，先确认原作者已停止写入，再比较 PR 的最新提交和交接记录。

## 交接时留下什么

在对应的 Issue 或 PR 更新以下内容，接手人从这里核对进度。

- 任务号、负责人、分支、基线与最新提交，是否已停止写入。
- 已改文件、待决问题和下一步，跨模块改动注明数据所有者。
- 自动检查链接、实际构建提交、产物摘要。分列真实 BDS、客户端与未执行项。
- 若为实机验收，记录脱敏的环境、复现步骤、预期与实际。未验收的事项继续留在看板上。

## 按目的查找

| 需要做的事 | 入口 |
|---|---|
| 准备可复现构建 | [构建指南](../BUILD.md)、[依赖](../DEPENDENCY.md)、[工作流](../.github/workflows/build.yml) |
| 接入原生事件 | [Host](../host/EternalHost)、[引擎接口](../host/EternalHost/native)、[项目架构](../ARCHITECTURE.md) |
| 增加业务功能 | [模块开发](../MODULE_DEVELOPMENT.md)、[SDK](../sdk/EternalSDK/README.md)、[Core 契约](PHASE2_API.md) |
| 调整数据结构 | [数据库](../DATABASE.md)、[迁移说明](../MIGRATION.md)、[编号 SQL](../migrations) |
| 排查构建和玩家行为差异 | [测试分类](../TESTING.md)、[隔离服启动](ISOLATED_QUICKSTART.md)、[实服证据表](ISOLATED_RELEASE_EVIDENCE.md) |

## 这次升级改变了什么

- BDS、客户端、加载器版本按[官方对应关系](https://levimc.org/LeviLamina/versions/)配套。引擎代码按上游的 `src/common/common`、`src/server/common` 和平台目录组织。更换 SDK 后应重建 Host 与模块。不能复用旧版 EnTT 布局、头文件或预链接数据。
- `LevelChunk` 已移除旧数字方块写入接口。天然铁矿观察保留生成调用、逐块写入与读回，并在批量替换和区块卸载时清除证据。只有在新存档真实观察到相关调用后才能确认识别率。
- 维护准入由 Host 在名单命中后重新查询 Core。撤权不能靠重启刷新。World 只在单独授权的存档重载遗物证据，原生物品的自然寿命保持不变。
- 风华使用最近 20 个 tick 间隔调整频率。首领可配置低血量阶段，已发出的预警仍按原计划处理。验证版和常规版保留独立配置。

## 提交与同步

1. 变更接口时核对结构体前缀、最小表长、调用线程与模块代次。迁移与嵌入的 SQL 同步修改，保持 LF 和逐字节一致。新套件登记在 [test-suites.json](../tools/test-suites.json)。
2. 运行 `python -B tools/sync_docs.py --write`，审阅差异，再按[构建步骤](../BUILD.md)验证。自动生成区只记录版本、配置和清单，验收结论由实际运行记录提供。
3. 在工作分支提交，通过 PR 核对构建、公开树和变更路径。若在含私人历史的镜像中开发，继续隔离本地历史与公开分支，避免将私人父提交、标签、玩家资料或配置推到远端。历史整理见[公开审计](PUBLICATION_AUDIT.md)。
4. 保留未通过和未执行项。正式服、发布标签和 Beta 的操作独立于本轮开发。
