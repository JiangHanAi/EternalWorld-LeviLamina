[简体中文](README.md) · [English](README_EN.md)

# 永恒世界 · EternalWorld

**山河万里，皆是江湖。**

《永恒世界》是一个面向 **Minecraft 基岩版专用服务端（BDS）** 的古风武侠长期生存项目。以原版探索、建造和生存为基础，加入钱庄、居所、江湖悬赏、知己与首领等玩法，让玩家能在同一个世界里慢慢积累、经商、结伴和远行。

仓库维护基于 **LeviLamina 的原生 C++20 插件和 SDK**。这里不提供公开服务器地址、世界存档或完整服务端安装包。

[任务](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues) · [开发看板](https://github.com/users/JiangHanAi/projects/1) · [里程碑](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestones) · [贡献指南](CONTRIBUTING.md) · [AI 协作](AGENTS.md)

## 先装起来，再选要测的玩法

**第一次用：打开[服主安装指南](docs/SERVER_QUICKSTART.md)**，按「选包 → 核对版本 → 安装 → 启动自检」操作。这里只提供插件，不包含 Minecraft 服务端或现成存档。

<!-- eternal:generated -->

Windows x64 · BDS **1.26.60.6** · LeviLamina **26.60.14** · 基岩版客户端 **1.26.60.5**

<!-- /eternal:generated -->

- **最新公开预发布：** [永恒世界 v0.1.0-alpha.2](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.2)（[Windows #83](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52354550442)，源码 `8836ad9`）。[下载唯一完整标准 ZIP](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip) · [SHA-256](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip.sha256)。使用 `Eternal` 目录；[历史 Alpha #74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74) 和 [历史 Alpha 1](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1) 保留，不混装。
- **主线新包（v0.1.0-alpha.2）：** [Windows 构建](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml) 每次成功构建只提供一个 `EternalWorld-windows-x64` 下载，内含同批标准 ZIP、SHA-256 与测试证据。Host 和八个内部模块完整包含；不再公开分发验证 DLL 或另一个隔离包。
- **核心可玩版来源：** [PR #29](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/29) 已合入 main，源文件树与通过的 [Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684) 相同。历史构建证据见[测试报告](TEST_REPORT.md)；新包的正式生产权限仍关闭。
- **想试签到、钱庄等模块：** 统一标准包默认只开核心；在独立测试世界配置所需模块，需开发验证 DLL 的奖励测试按[内部隔离验证指南](docs/ISOLATED_QUICKSTART.md)自行生成夹具，不安装到正式服。真实 BDS 双轮启停与单人 PC 签到保存重载已验证；整单结案、其余奖励、双人及安卓验收仍待完成。

- **新手路线与普通钟：** 统一标准包可选离线钟表预设；按授权配置相应模块后，钟表总菜单含手册 → 签到 → 免费驿站 → 在期首条委托。详见[服主安装指南](docs/SERVER_QUICKSTART.md)及[最新构建证据](TEST_REPORT.md)。预设不自动启用六个业务模块，不发物品。
- **新版服体检与备份：** [服主运维指南](docs/OWNER_READINESS.md)提供可选的只读体检、停服快照与独立目录恢复演练；工具从仓库单独下载，正常安装不用 Python。

[项目状态](CURRENT_STATUS.md) · [构建与打包（开发者）](BUILD.md) · [版本与依赖](DEPENDENCY.md) · [变更记录](CHANGELOG.md)

## 现在能测试什么

**主线核心可玩版（2026-12-28）：** 玩家通过普通钟或 `/eternalmenu` 可继续本人新手行囊（300 两、账号绑定电子手册、四种普通物品）、签到、历史补签、3/7/15 日连签与已发布悬赏原单。按同一原回执确认、查询与恢复，结果未知不自动重新发放。30 日《江湖月帖》仍为政策审核；独立保存证明由服主核验，不把活跃内存当作到账。仅有明确隔离授权时才能实际交付，常规包不开放这些资产路径。

| 模块 | 已接入的玩法或服务 | 重点验收 |
|---|---|---|
| Core | 认证会话、职司、资产账本、回执和事件投递 | 身份变更、原单重放和旧账对账 |
| Commerce | 钱庄、伴礼、收购和寄售。确认转账时复查收款人及费用 | 物价和配方依据、满包、掉线和重启后交付 |
| Life | 新手整包、签到、补签、3/7/15 日连签、知己与委托进度 | 经验和物品真实存盘、重复领取、跨日边界 |
| World | 宅地、旅行、切磋、活塞与漏斗的部分保护。隔离遗物可按原实体及物品恢复剩余保护时间 | 真实区块重载、原物消失、改写、自动转移与传送结算 |
| Content | 版本化公告、指南、NPC 与悬赏定义。按已发布版本核对奖励，悬赏堂本人原单领取与恢复 | 任务来源、周期切换、原奖励与实际到账 |
| Management | 警示、申诉、审批和审计。维护准入同时检查名单与当前 Core 角色 | 登录前撤权、处罚执行及独立回执 |
| Presentation | 移动端菜单、HUD、称号和诗笺。风华低于 18 TPS 降频，低于 16 TPS 暂停 | 手机显示、资源包、服务器列表标题与恢复 |
| Encounters | 首领召唤、伤害归因、奖励复核与低血量反击阶段 | 双人击杀、预警时序、重启和发奖防重 |

上表包含需单独授权的隔离功能。具体条件见[功能整合](docs/FUNCTIONAL_INTEGRATION.md)、[收尾清单](docs/RELEASE_CLOSURE.md)和[实服证据表](docs/ISOLATED_RELEASE_EVIDENCE.md)。

## 工程结构

LeviLamina 只加载 `Eternal` 插件的 `EternalHost.dll`，核心模块为 `modules/EternalCore.dll`。Host 负责引擎事件、原生接口和内部模块生命周期。八个内部 DLL 通过 EternalSDK 的版本化 C 接口通信，各自维护私有数据。跨库的银两、经验和实物按原订单、回执与存盘证据逐项核对。

[架构](ARCHITECTURE.md) · [API](API.md) · [ABI](ABI.md) · [SDK](sdk/EternalSDK/README.md) · [数据库](DATABASE.md) · [开发交接](docs/HANDOFF.md)

## 贡献与许可证

提交问题时请注明分支、提交 SHA、运行环境和能复现的原始现象。不要上传真实玩家资料、存档、凭据或生产配置。参见 [贡献指南](CONTRIBUTING.md) 和 [安全报告](SECURITY.md)。

自研源码按 [MIT](LICENSE) 授权，上游组件各自遵守原许可证，见 [第三方声明](THIRD_PARTY_NOTICES.md)。仓库不分发 BDS、LeviLamina 二进制、微软工具链或原版游戏资产。项目与 Mojang、Microsoft 和 LeviLamina 上游无隶属关系。
