[简体中文](README.md) | [English](README_EN.md)

# EternalWorld · LeviLamina

以 Minecraft Bedrock Dedicated Server 与 LeviLamina 为运行环境的原生 C++ 服务器工程。目标架构是一个薄加载插件 **EternalHost**、八个内部原生模块，以及面向开发者的 EternalSDK C/C++ 接口。Host 接触引擎；模块按业务职责拆分，通过版本化接口协作。

Phase 1.5 工程化验收已完成，原 [Windows 云 CI](https://github.com/JiangHanl/EternalWorld-LeviLamina/actions/runs/37199429155) 和真实 BDS 记录保留。Phase 2 已标记 **DEVELOPMENT COMPLETE**：身份、权限、Capability、Money/Reputation、拒绝回执、审计与正式消费者接口（独立 Core API 1.3）；范围见 [独立报告](docs/PHASE2_TEST_REPORT.md)。Phase 3（Commerce：钱庄/税/伴礼/收购/寄售/交付）正在实施，五个业务域与 Core 授权写入闭环已落地，见 [计划](docs/PHASE3_PLAN.md) 与 [交接](docs/HANDOFF.md)。正式资产 feature bits 保持 0；[功能整合状态](docs/FUNCTIONAL_INTEGRATION.md) 单独区分新代码与旧验收证据，非 Core 模块仍默认关闭。完整生存玩法尚未交付。日常开发采用 [七类测试](TESTING.md)，人工客户端缺项集中 [开服前验收](PRE_RELEASE_CHECKLIST.md)。

Phase 2 SDK 1.3 的云 CI 已通过：SDK/域/合成集成、真实 DLL 消费者/崩溃重放与生产隔离全部覆盖；两个 Artifact 已下载核验，云正式 DLL 完成两轮真实 BDS 启停回归。真实玩家身份、权限与资产验收单独记录，不能由 CI 替代。

| 入口 | 内容 |
|---|---|
| [当前状态](CURRENT_STATUS.md) / [测试报告](TEST_REPORT.md) | 已验证范围与未完成项 |
| [架构](ARCHITECTURE.md) / [路线图](ROADMAP.md) | Host 与八模块边界、实施门槛 |
| [构建](BUILD.md) / [依赖](DEPENDENCY.md) | 固定工具链、构建和版本回归 |
| [API](API.md) / [ABI](ABI.md) / [模块开发](MODULE_DEVELOPMENT.md) | C ABI 与 C++ 辅助接口 |
| [数据](DATABASE.md) / [迁移](MIGRATION.md) | 唯一资产权威、恢复边界 |
| [贡献](CONTRIBUTING.md) / [安全](SECURITY.md) | 开发约束与问题报告 |

源码、运行文件和私人运营数据分离。仓库不提供 BDS、LeviLamina 二进制、世界、玩家数据库、运营者身份、密钥或原版资源。依赖版本与来源记录在工具链清单；公开包只包含经审查的自研产物、配置示例和许可证。

自主实现采用 [MIT](LICENSE)。上游依赖不因此变更许可证，详见 [第三方声明](THIRD_PARTY_NOTICES.md)。本项目与 Mojang、Microsoft 和 LeviMC 无隶属关系。

## 运行架构与模块

```text
BDS + LeviLamina
└─ plugins/Eternal/
   ├─ manifest.json → EternalHost.dll
   ├─ modules/ → 八个独立 DLL
   └─ config/ data/ logs/ resources/
```

Host 只负责发现、依赖解析、ABI/能力检查、生命周期、Service Registry、EventBus 与错误隔离。内部 DLL 不是独立 LeviLamina NativeMod。最终运行不依赖 YEssential、LSE、LegacyMoney、LegacyRemoteCall、iListenAttentively 或 PLand。

| 模块 | 业务职责 |
|---|---|
| EternalCore | 唯一身份、权限、资产、事务、账本、审计、回执与恢复权威 |
| EternalCommerce | 钱庄、税、交易、商店与寄售 |
| EternalLife | 签到、成长、任务进度与资格 |
| EternalWorld | 传送、保护道具、死亡、PVP、NPC 与宅地 |
| EternalContent | 公告、委托与活动定义 |
| EternalManagement | 职司、管理面板、审批与处罚 |
| EternalPresentation | UI、主题、HUD、MOTD、诗笺与粒子 |
| EternalEncounters | Boss、战斗归因与奖励请求 |

Core 当前提供 Phase 2 基础设施及开发验收入口，生产资产 API 尚未开放。`EternalCommerce` 已进入 Phase 3 实施（含转账税、伴礼、寄售、收购与交付域），默认仍关闭；P4–P9 的阶段切片和待接入事项见 [功能整合状态](docs/FUNCTIONAL_INTEGRATION.md)。

## SDK 与开发

跨 DLL 使用 Stable C ABI，开发层提供 Modern C++ EternalSDK。Module ABI 1.0、旧 Core API 1.0 和独立 Core API 1.3 分别版本化；新表保留完整 1.1 / 1.2 前缀，结构携带版本与大小，能力须显式查询。边界不传递 STL 对象、异常或 SQLite 句柄，分配方负责释放。同步通信走 Service Registry，广播走 EventBus；禁止读取其他模块私有源码或数据库。

新模块从 [标准模板](templates/EternalModule/README.md) 开始，只需阅读 [SDK](sdk/EternalSDK/README.md)、[MODULE_DEVELOPMENT](MODULE_DEVELOPMENT.md) 和 Example Module。优先扩展已有业务域，形成独立业务域才增加 DLL target。

## 安装与配置

1. 单独准备合法取得的 BDS **1.26.51.1** 与 LeviLamina **26.51.6**；本仓库不分发它们。
2. 从通过的 [Windows Actions 构建](https://github.com/JiangHanl/EternalWorld-LeviLamina/actions/workflows/build.yml) 下载 `EternalWorld-windows-x64` Artifact，校验 ZIP 对应的 `.sha256`，将 `Eternal/` 放入服务端 `plugins/`。
3. 将 `config/modules.example.json` 复制为 `config/modules.json`。Core 必须启用，其余业务骨架保持关闭（含 Commerce，除非明确进入 Phase 3 验收）。只有掌握经认证的服主稳定身份后才填写私人 `config/core/core.json`；空 Owner 示例不能用作活动配置。缺少 Core 配置时仅健康诊断，不自动选择首位玩家。开发验证和生产资产默认关闭。
4. 启动后检查 `ecore status`、`ecore selfcheck`、`eternal status`、`ll list`；后者应只列出 Eternal。替换 DLL 前正常 `stop`，更新保留配置与数据。

[部署工具](tools/Deploy-Host.ps1) 可复制本地构建，并仅在缺失时创建活动配置；[配置示例](config/modules.example.json) 不含运营者身份。

## 编译、Artifact 与 Release

主要环境是 GitHub Actions Windows x64 / Server / Release，固定 LLVM **22.1.0**、XMake **3.1.1**、C++20 与 **MD** runtime，来源与摘要见 [构建锁](tools/build-lock.json)。Host 和每个模块拥有独立 target；CI 构建九个 DLL，运行 SDK、Core、Host、配置和实际 DLL 测试，再生成 `EternalWorld-<commit>-windows-x64.zip` 与 SHA256。

本地复现与保留的便携工具见 [BUILD](BUILD.md)。云 CI 不运行 BDS；实服验收独立记录。Artifact 只含 Eternal、自研 DLL、示例配置、构建信息和许可证，不含服务端、世界、数据库或日志。

已通过的云构建源码为 `93dbe05eba4410b73c5c9ce27e16888949e49d58`，Artifact 为 `11302132760`，运行包含 39 条 allowlist 文件和九个 DLL。其实际下载产物已在 BDS **1.26.51.1** / LL **26.51.6** 复验，无玩家参与；这不代表玩家资产或客户端玩法验收。

[Release 工作流](.github/workflows/release.yml) 对已有 `v0.x.y-alpha.N` tag 重新 Build / Test / Pack / SHA256，然后建立草稿预发布。版本记录 Eternal、API、ABI、LL 与 BDS 兼容组合。当前未宣称稳定 1.0 或已经发布 Release。

贡献请阅读 [CONTRIBUTING](CONTRIBUTING.md) 并附复现与测试；安全报告遵循 [SECURITY](SECURITY.md)，不要公开玩家资料或凭据。Phase 1 回滚标签只保留在本地私人历史中。
