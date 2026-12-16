[简体中文](README.md) · [English](README_EN.md)

# 永恒世界 · EternalWorld

**山河万里，皆是江湖。**

《永恒世界》是一个面向 **Minecraft 基岩版专用服务端（BDS）** 的古风武侠长期生存项目。以原版探索、建造和生存为基础，加入钱庄、居所、江湖悬赏、知己与首领等玩法，让玩家能在同一个世界里慢慢积累、经商、结伴和远行。

仓库维护基于 **LeviLamina 的原生 C++20 插件和 SDK**。这里不提供公开服务器地址、世界存档或完整服务端安装包。

> **2026-12-16 · 开发分支快照**
>
> 以下描述的是 [近期开发源码](https://github.com/JiangHanAi/EternalWorld-LeviLamina/tree/development/phase3-9-functional-20261216)。主分支尚未合入这轮功能，当前源码未完成统一 Windows 构建、真实客户端或开服验收。默认配置只启用 Core；业务入口须按各模块的授权和隔离要求启用，不能通过打开全部开关直接开服。

## 玩法和实现范围

| 玩法方向 | 目前的开发源码 | 未完成或待验收 |
|---|---|---|
| **钱庄与商贸** | 本人余额、账簿和富甲榜；转账确认时重新核对在线收款人和手续费。隔离存档授权后，可核验伴礼本金和原领取、处理指定原托管收购，并将到期未售的合格寄售送回唯一原取件单。 | 正式物料价格、配方审计及迁移；满包、掉线、重启后的实物对账。 |
| **签到与成长** | 普通签到逐项核对原银两、声望、经验存盘及所需物资。原单全部核实后才结算对应服务日并计入连签。已有按实际经验球拾取累计的隔离路径。 | 补签已有原账核对、发奖组件和全凭证结算入口，尚未开放玩家付费启动；连签里程碑及其他经验来源仍待补齐。 |
| **宅地与旅行** | 本人主居所和核心地标有免费入口；隔离档普通居所须明确确认 5 两，先托管，核对同一玩家抵达后才结账。隔离世界支持部分公共地形、宅地和交互保护。 | 其他付费旅行、完整遗物保护、活塞等间接交互；隔离档重返故地已接经本人确认的原死亡记录、150 两托管和抵达结算，重连后不采用未经当前会话确认的旧死亡点。 |
| **悬赏与首领** | 隔离档已有真实敌对击败、成熟小麦和主世界地面远行凭证；天然铁矿只接入原生生成过程可证的隔离路径。已授权的原悬赏可逐项核验银两、声望与经验，首领可核对原账和获准物品。 | 其他来源的任务进度、正式首领模板与技能；真实双人归因、离线恢复和发奖存盘验收。 |
| **运营与展示** | 有版本化江湖告示、部分真实主城 NPC、本人 HUD、权威声望榜，以及凭实际签到或悬赏原单认定的荣誉。隔离版付费称号可按本人原账切换佩戴，声望只作门槛。隔离策略可对原预警之后的新转账或伴礼出资作限时处理。 | 付费称号仍须真实客户端核验；正式风华、维护准入及部分管理动作；固定引擎版本的双字段 MOTD 仍无已验证的独立接口。 |

完整边界和近期改动请看 [功能整合](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/development/phase3-9-functional-20261216/docs/FUNCTIONAL_INTEGRATION.md) 与 [发布收尾清单](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/development/phase3-9-functional-20261216/docs/RELEASE_CLOSURE.md)。

## 工程架构

```text
Minecraft BDS + LeviLamina
└─ EternalHost.dll                 ← 唯一直接加载的 LeviLamina 插件
   ├─ EternalCore.dll              ← 认证、权限、资产、账本、回执与审计
   ├─ EternalCommerce.dll          ← 钱庄、伴礼、集市、收购与寄售
   ├─ EternalLife.dll              ← 签到、经验、成长、知己与悬赏进度
   ├─ EternalWorld.dll             ← 宅地、居所、旅行、保护与死亡记录
   ├─ EternalContent.dll           ← 告示、指南、活动与悬赏定义
   ├─ EternalManagement.dll        ← 职司、案件、审批及运营审计
   ├─ EternalPresentation.dll      ← 表单、HUD、主题、诗笺与称号展示
   └─ EternalEncounters.dll        ← 首领、战斗归因与奖励
```

Host 管理生命周期、服务注册和引擎边界。八个内部模块通过 **EternalSDK 的版本化 C ABI** 与事件总线协作，不共享 SQLite 句柄或读取彼此的私有数据库。Core 是身份、权限与钱包的唯一权威；跨模块交付应能核对原单。结果不明时保留待核状态，不自动重扣、重发或重传。

[架构说明](ARCHITECTURE.md) · [API](API.md) · [ABI](ABI.md) · [SDK](sdk/EternalSDK/README.md) · [模块开发](MODULE_DEVELOPMENT.md)

## 构建和隔离验证

1. 查看 [构建指南](BUILD.md) 和 [工具链锁](tools/build-lock.json)。当前固定目标是 **Windows x64 / BDS 1.26.51.1 / LeviLamina 26.51.6**，用 xmake 和固定 LLVM 工具链编译。
2. 仅使用与目标提交对应的 [Windows Actions 产物](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml)，并核对 SHA-256。旧产物只能验证它对应的历史提交。需要自己编译或修改模块时，从 [构建指南](BUILD.md) 开始。
3. 准备独立测试世界，用 [模块配置示例](config/modules.example.json) 起步。运营者身份、权限范围和业务策略由验证过的私有配置提供；热替换 DLL、使用正式世界试跑或照搬历史通过结论都不在验收流程内。

验收顺序：**候选提交构建与测试 → 同一产物在隔离 BDS 上核验 → 真实客户端、掉线／重载、背包与原账复核**。证据分级见 [测试策略](TESTING.md)、[开服前清单](PRE_RELEASE_CHECKLIST.md) 和 [隔离服证据表](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/development/phase3-9-functional-20261216/docs/ISOLATED_RELEASE_EVIDENCE.md)。

## 贡献与许可证

提交问题时请注明分支、提交 SHA、运行环境和能复现的原始现象。不要上传真实玩家资料、存档、凭据或生产配置。参见 [贡献指南](CONTRIBUTING.md) 和 [安全报告](SECURITY.md)。

自研源码按 [MIT](LICENSE) 授权，上游组件各自遵守原许可证，见 [第三方声明](THIRD_PARTY_NOTICES.md)。仓库不分发 BDS、LeviLamina 二进制、微软工具链或原版游戏资产。项目与 Mojang、Microsoft 和 LeviLamina 上游无隶属关系。
