[简体中文](README.md) · [English](README_EN.md)

# 江湖世界 · JiangHuWorld

**山河万里，皆是江湖。**

《江湖世界》是一个面向 **Minecraft 基岩版专用服务端（BDS）** 的古风武侠长期生存项目。以原版探索、建造和生存为基础，加入钱庄、居所、江湖悬赏、知己与首领等玩法，让玩家能在同一个世界里慢慢积累、经商、结伴和远行。

仓库维护基于 **LeviLamina 的原生 C++20 插件和 SDK**。这里不提供公开服务器地址、世界存档或完整服务端安装包。

[任务](https://github.com/JiangHanAi/JiangHuWorld-LeviLamina/issues) · [开发看板](https://github.com/users/JiangHanAi/projects/1) · [里程碑](https://github.com/JiangHanAi/JiangHuWorld-LeviLamina/milestones) · [贡献指南](CONTRIBUTING.md) · [AI 协作](AGENTS.md)

新构建的 9 个 DLL 统一使用 `JiangHuWorld` 前缀。新命令写作 `/jianghu`，旧 `/eternal` 为兼容别名。`v0.1.0-alpha.1` 的 `modules.json` 无须手工改写：仅对原装模块路径，新宿主优先读取新命名 DLL。模块 ID、存档与既有接口不变。更新请先停服并备份；不要混用不同版本的 DLL。

## 八模块隔离内测

<!-- eternal:generated -->

Windows x64 · BDS **1.26.60.6** · LeviLamina **26.60.14** · 基岩版客户端 **1.26.60.5**

<!-- /eternal:generated -->

在 [Windows 构建记录](https://github.com/JiangHanAi/JiangHuWorld-LeviLamina/actions/workflows/build.yml)中选中目标提交。要试用全部八个模块，请下载 **`JiangHuWorld-isolated-windows-x64`**，按[隔离服指南](docs/ISOLATED_QUICKSTART.md)生成本机配置。常规包 `JiangHuWorld-windows-x64` 仅默认启用 Core。两套 DLL 不可混装。

新构建使用 `plugins/JiangHuWorld`。仍使用 Windows 构建 58 时，按该包内的说明和脚本部署到独立的 `plugins/Eternal`。两个版本请分开测试，勿手动改名或混装。

当前为 Alpha。旧版 26.51 存档和新测试实例应保持隔离。核对 [Windows 测试记录](TEST_REPORT.md) 后，仍需在同一产物上完成真实服务端、双客户端和存档验收。

[项目状态](CURRENT_STATUS.md) · [下一步](TODO.md) · [构建](BUILD.md) · [版本与依赖](DEPENDENCY.md) · [变更记录](CHANGELOG.md)

## 现在能测试什么

| 模块 | 已接入的玩法或服务 | 重点验收 |
|---|---|---|
| Core | 认证会话、职司、资产账本、回执和事件投递 | 身份变更、原单重放和旧账对账 |
| Commerce | 钱庄、伴礼、收购和寄售。确认转账时复查收款人及费用 | 物价和配方依据、满包、掉线和重启后交付 |
| Life | 入服、签到、补签、知己、连签与委托进度 | 经验和物品真实存盘、重复领取、跨日边界 |
| World | 宅地、旅行、切磋、活塞与漏斗的部分保护。隔离遗物可按原实体及物品恢复剩余保护时间 | 真实区块重载、原物消失、改写、自动转移与传送结算 |
| Content | 版本化公告、指南、NPC 与悬赏定义。按已发布版本核对奖励 | 任务来源、周期切换、原奖励与实际到账 |
| Management | 警示、申诉、审批和审计。维护准入同时检查名单与当前 Core 角色 | 登录前撤权、处罚执行及独立回执 |
| Presentation | 移动端菜单、HUD、称号和诗笺。风华低于 18 TPS 降频，低于 16 TPS 暂停 | 手机显示、资源包、服务器列表标题与恢复 |
| Encounters | 首领召唤、伤害归因、奖励复核与低血量反击阶段 | 双人击杀、预警时序、重启和发奖防重 |

上表包含需单独授权的隔离功能。具体条件见[功能整合](docs/FUNCTIONAL_INTEGRATION.md)、[收尾清单](docs/RELEASE_CLOSURE.md)和[实服证据表](docs/ISOLATED_RELEASE_EVIDENCE.md)。

## 工程结构

LeviLamina 只加载 `JiangHuWorld` 插件的 `JiangHuWorldHost.dll`，核心模块为 `modules/JiangHuWorldCore.dll`。Host 负责引擎事件、原生接口和内部模块生命周期。八个内部 DLL 通过 EternalSDK 的版本化 C 接口通信，各自维护私有数据。跨库的银两、经验和实物按原订单、回执与存盘证据逐项核对。

[架构](ARCHITECTURE.md) · [API](API.md) · [ABI](ABI.md) · [SDK](sdk/JiangHuWorldSDK/README.md) · [数据库](DATABASE.md) · [开发交接](docs/HANDOFF.md)

## 贡献与许可证

提交问题时请注明分支、提交 SHA、运行环境和能复现的原始现象。不要上传真实玩家资料、存档、凭据或生产配置。参见 [贡献指南](CONTRIBUTING.md) 和 [安全报告](SECURITY.md)。

自研源码按 [MIT](LICENSE) 授权，上游组件各自遵守原许可证，见 [第三方声明](THIRD_PARTY_NOTICES.md)。仓库不分发 BDS、LeviLamina 二进制、微软工具链或原版游戏资产。项目与 Mojang、Microsoft 和 LeviLamina 上游无隶属关系。
