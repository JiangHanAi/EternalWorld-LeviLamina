# 当前状态与历史验收

## 2026-12-29 · Alpha.2 已公开预发布

[v0.1.0-alpha.2](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.2) 已公开预发布，[Windows #83](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52354550442) 两项作业通过、[发布验证](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52359536746) 成功。确切发布源 `8836ad9b857b7b93c2e71a87a542350363285f94`，唯一标准 ZIP 含 9 DLL / 53 个生产文件，配套 SHA-256。隔离夹具仍在 CI 内测试，不单独分发。原服未更新；正式资产仍默认关闭，本版本的真实 BDS、安卓与双人验收仍未完成。

## 2026-12-28 · 核心可玩版历史验收

[PR #29](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/29) 已合并到 main（`14fec10`）；其 Git 文件树与 [Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684) 的合成构建 `80d3bfd` 完全相同。新增玩家新手整包、普通签到恢复、历史补签、3/7/15 日连签、悬赏原单领取与恢复；仍保留明确隔离授权、每条原单、证据和防重发边界。

- **开发验证**：Windows 原生九 DLL、分类、迁移和隔离打包全部通过。真实隔离 BDS 两轮启停、八模块启用、卸载/重载和清理成功。
- **单一真实 PC**：普通签到冻结并实际观察 95 两、10 声望、117 XP、纸×7；独立两次停服存档复制匹配计划物资指纹和 117 XP，未增加发放尝试。原包裹仍待核验，未提交 Owner 最终复核，不能标为整笔结算。
- **待验**：新手整包、补签/连签、悬赏、异常掉线/满包、安卓与双人、负载及生产验收；30 日月帖仍未开放，独立存盘证明未自动化。
- **当时公开发布**：[Alpha #74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74) 仍对应 `73223c5`，不是新主线候选；原服未更新，相关 Issue 不关闭。见[测试报告](TEST_REPORT.md)与[最新安装指南](docs/SERVER_QUICKSTART.md)。

## 当前命名与测试批次

当前源码恢复「永恒世界」命名：插件标识 `Eternal`，入口 `EternalHost.dll`，核心 `modules/EternalCore.dll`。历史 [Alpha 1](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1) 保留当时的 `JiangHuWorld` 命名；不同批次的 DLL、配置、证据不得混用。

## 2026-12-22 · 历史主线（PR #27）

服主离线预设、普通钟表总菜单、入口顺序和返回、私有宅地预览及新手四站路线已通过 [PR #27](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/27) 合入 main（10b8fe0）。[Windows #71](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848) 完整通过：Host 与八模块、实际 DLL 集成、生产隔离、122 份迁移和打包。合并提交与被验证的 PR 候选文件树相同。

玩家从普通钟或 /eternalmenu 进入「新手路线 · 初入永恒」，依次查看手册、签到、已开放的免费驿站与在期委托。引导不自动发奖，访问书签仅限本次登录；普通包仍默认仅开 Core。最新安装、验证及产物入口见[服主指南](docs/SERVER_QUICKSTART.md)和[测试报告](TEST_REPORT.md)。该批真实 BDS、PC/手机与双人发奖当时仍待验；2026-12-23 已公开 Alpha #74，当前证据以上方新版记录为准。

## 2026-12-21 · Alpha 主线与历史验收基线

八模块和 [26.60 系列](DEPENDENCY.md)适配已通过 [PR #5](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/5) 合入 `main`，合并提交为 [`e97b33c`](https://github.com/JiangHanAi/EternalWorld-LeviLamina/commit/e97b33c461636f9ede2c59f56b935a65f5c2049f)。后续开发从最新主线单独建分支。

[Windows 构建 58](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50659335150) 已生成八模块隔离包。真实 BDS 双人验收尚未执行，Beta 尚未发布。按[任务顺序](TODO.md)先核对隔离实例和双人身份，再核对签到、悬赏与首领发奖。最新结论以 [Issues](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues) 和对应的脱敏记录为准。

| 问题 | 结论与入口 |
|---|---|
| 当时能做什么 | 使用当批历史八模块隔离夹具测试联动。新构建见上方统一标准包与[内部验证指南](docs/ISOLATED_QUICKSTART.md) |
| 代码实现到哪里 | [P3–P9 实现范围](docs/FUNCTIONAL_INTEGRATION.md)及[剩余工作](docs/RELEASE_CLOSURE.md) |
| 有哪些可验证结果 | [构建和测试记录](TEST_REPORT.md)。历史 26.51 结论只适用于当时的产物 |
| 距离开服还有什么 | [同一构建的实服验收](docs/ISOLATED_RELEASE_EVIDENCE.md)、[客户端和发布检查](PRE_RELEASE_CHECKLIST.md)、迁移对账、恢复与负载测试 |
| 开发从哪里继续 | [交接](docs/HANDOFF.md)、[优先事项](TODO.md)、[构建步骤](BUILD.md) |

## 历史记录

以下是各阶段原始结论。文中的“当前”“尚未实现”等表述只对应所在批次。


2026-12-14 · Phase 3 结算修复。转账按总额扣款、净额入账，差额在 Core 回执中单列为税款，未新增收税账户。寄售、伴礼和转账仅在确认付款后提交业务状态。Commerce 迁移 006 保存结算请求，结果不明时保留原请求等待同键重试或对账。升级前应备份数据库，历史异常单据需另行核对。合成身份的[验证版 DLL 测试](tests/Host/commerce_module_tests.cpp)覆盖四项回归，未进行本版实服或真实客户端验收。正式资产写入仍关闭。

更新：2026-10-06。Phase 2 自动化收尾完成并标记 DEVELOPMENT COMPLETE：SDK 1.3 后台消费者、八身份 harness、真实 DLL 消费者/崩溃重放与生产隔离的完整构建、测试、云 CI 与云 Artifact 真实 BDS 两轮回归全部通过。生产仍为 PENDING REAL CLIENT，未执行的真实客户端项统一 DEFERRED_REAL_CLIENT，集中在 [开服前清单](PRE_RELEASE_CHECKLIST.md)。正式资产 feature bits 仍为 0，七业务模块仍 PLANNED / disabled。详细结果见 [报告](docs/PHASE2_TEST_REPORT.md)、[策略](TESTING.md) 与 [云证据](docs/phase2-sdk13-cloud-evidence.json)。

P3–P9 工作源码状态、未完成项与验收边界见 [功能整合状态](docs/FUNCTIONAL_INTEGRATION.md)。旧验收记录与新源码严格分开，不使用估算完成率。

SDK 1.2 历史证据保留：12 套测试、152 组计数测试与云产物回归通过，单个真实服主身份、资产、幂等、Builder 授予、SDK 调用和过期页面通过；内部重启保持及正式两轮 BDS 启停通过。不能把这些旧结果移用到新 DLL，或把服务端读取写成真实玩家重连。

下表及其后段落是保留的 Phase 1.5 历史范围；本阶段的新源码、DLL 和真实玩家结果单独验证，不能继承其通过结论。

| 范围 | 已知结果 |
|---|---|
| Phase1最小Core | 历史真实BDS加载/健康命令/ABI自检/停用恢复/正常停服/完整重启通过 |
| 独立事务域 | 17组真实SQLite/C++测试通过，含进程退出恢复；与旧基线实现保持一致 |
| Phase1.5本地构建与测试 | Host与八内部DLL完成本地编译/链接，七个console测试及Core/Module两套SDK契约验证通过；不等同官方xmake云CI或BDS验收 |
| Host线程交接 | 首次及终止交接通过23组mock与新Host真实复验；最终交接须OS句柄证明服务器线程退出 |
| Phase1.5真实BDS | PASS：本地产物与实际云Artifact分别完成两次启动/停服、手动停用恢复、自检和完整重启；终止cleanup PASS、退出码0，无玩家 |
| Windows云CI与Artifact | PASS：源码93dbe05eba4410b73c5c9ce27e16888949e49d58，run37199429155/job111427872268；Artifact11302132760，39条allowlist、九个DLL |
| 源码公开审查 | 首次156文件源码索引与公开父链核对通过；当前163文件工作树与收尾索引扫描通过，每次更新持续复核公开父链 |
| 原生玩家资产/能力链 | Phase2未实现，Core资产API返回UNSUPPORTED，feature bits为0 |
| 七个业务模块/迁移/客户端视觉 | 七模块PLANNED且默认禁用；功能、旧数据迁移和玩家客户端验收未完成 |

历史Phase1固定组合为BDS1.26.51.1/LL26.51.6，最小DLL摘要与验收在docs/phase1-evidence.json。旧架构曾因遗漏SymbolProvider在首命令失败，补官方依赖后重启回归通过。这个结论不能移用到新的Host DLL。

Phase1.5最初的manifest误将加载器声明为插件依赖，已移除并采用server平台声明；随后真实启动暴露Load发生在启动线程、Enable发生在服务器线程。Host仅在成功Load、首次Enable尝试之前且完全静止时显式交接一次绑定线程，之后拒绝旧线程和再次交接。

此前Host在BDS1.26.51.1/LL26.51.6的启动与命令检查通过，但rawlog复查发现stop换线程导致Host停用失败。先前仅凭退出码0得出的完整生命周期PASS已撤回，该失败记录保留。

终止交接现已通过23组mock及新Host真实复验：保留服务器线程Windows同步句柄，Stopping期间的非绑定线程请求只延后；typed leaveGameSync的origin返回后，必须确认该句柄已signaled才最终交接、逆序停用/卸载并永久禁止启用。普通Disable线程限制不放宽，SDK仅增加契约注释、布局不变。

本地Host的两次真实运行均通过启动、Core服务健康检查、手动停用/恢复、自检与完整重启检查；两次stop都明确记录内部模块已停用并卸载的cleanup PASS，退出码均为0，日志无关闭Eternal错误。LL列表仅一个Eternal mod，features=0，未连接玩家。该Host SHA-256为4a4bef31d753fb07918b4d0fee4e7a4ea6475cb3e14d012e0844e4e6ccade9db；对应证据在docs/phase1.5-evidence.json。

实际Windows云CI已通过，其下载Artifact随后部署至BDS1.26.51.1/LL26.51.6并完成两次真实运行：首轮手动disable/enable、自检、完整重启、双终止cleanup PASS及退出码0；无玩家，服务器已停止。云Host SHA-256为c0e69f8818e997e4a4eb0c2de9bfc911ac1debc3f039c6839e18b05f4614d994，使用固定LLVM22.1.0、XMake3.1.1、C++20、MD及API/ABI1.0。独立云证据在docs/phase1.5-cloud-evidence.json。本地与云产物分别验收，不能混用摘要。

首次云CI37193348084在libhat官方依赖安装/下载阶段失败，后续改用固定摘要的官方归档后通过，失败历史保留。Phase1.5完成不表示玩法交付，Phase2可信身份、权限/能力链与玩家资产接入尚未实现。

云构建与产物验收严格绑定源码93dbe05eba4410b73c5c9ce27e16888949e49d58。本轮后续仅文档/证据更新，不表示最终文档提交重新编译了DLL；产物仍按各自摘要识别。

Core域只成功请求有正式持久回执；拒绝请求、队列工作流、邮件/物品交付、原生投影及外部能力链仍待实现。测试身份为合成数据，运营者身份由私人配置提供，不在源码预置。

阅读顺序：ARCHITECTURE → API/ABI → DATABASE → BUILD/DEPENDENCY → TEST_REPORT/TODO。公开树审计和许可证检查是发布门槛，不等同玩家安全或功能验收。
