# 测试报告

**新构建产物规则（v0.1.0-alpha.2）：** 标准安装 ZIP、SHA-256 与分类测试证据收在同一个 `EternalWorld-windows-x64` artifact，隔离夹具仍生成并在 CI 内执行，但不再独立上传。下文历史隔离包及证据链接只对应原批次；新构建仍需实际 BDS 和认证客户端验收。

## 2026-12-29 · Alpha.2 公开预发布

- [v0.1.0-alpha.2](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.2) 的精确源提交为 `8836ad9b857b7b93c2e71a87a542350363285f94`，主线 [Windows #83](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52354550442) 两项作业成功（repository/windows），正式发布[验证作业](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52359536746)成功。
- [唯一 CI 产物](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52354550442/artifacts/18074364761)（外层 SHA-256 `87cb8604a5a6640aea1b4f86198cacf8b400a66390992070d467b4e13b432a22`）包含标准 ZIP、校验文件和同次分类证据 JSON。正式发布仅包含 [标准 ZIP](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip) 与[同名 SHA-256](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip.sha256)；ZIP 共 8,878,657 字节，SHA-256 `bef472c4fbf4135bf966c8c655fc71709646250a40f4e113851372abdad35a2f`。
- 发布门禁已复核原始 artifact 摘要及内部 53 个允许路径、9 个 DLL、分类测试 PASS、生产配置安全默认、公开资产摘要和 tag 提交。迁移/回滚与内部隔离仍在 CI 完成；独立开发夹具未分发。
- **验收范围：** 通过云端 Windows CI 与真实 DLL、迁移和包边界检查；本批次未新增真服 BDS、真实客户端、双人或安卓测试，不等同于生产资产验收。原服、历史发布与历史证据不变。

## 2026-12-28 · 核心可玩版（PR #29）

[Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684) 完整通过。PR head `e0685dd98f0a8ced51584c93eb1a5cdeb5f6f06e`，CI 实际合成构建 `80d3bfde54c33325363588e9a0702050591fe7ca`，主线合并 `14fec10f3c84dcd039983137d403d1cc2de399e9`；后两者 Git tree 均为 `cffc216102b62c3d6251f260c3cdf63276d8d86d`。候选 #75 的两处窄化修复后重新通过。对应 9 DLL、分类测试、生产隔离、122 项迁移回滚/恢复/重放及打包均通过；合成表单、Life Domain 7 组、Commerce Domain 44 组通过。

- [标准 Windows x64 包](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684/artifacts/17955018038)、[隔离八模块包](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684/artifacts/17955212540)、[分类证据](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684/artifacts/17955426958)。隔离内层 ZIP SHA-256：`31a564d442bee2afe9641abcf60f4970ff0b7e2789e336b53eaa0067f6bf0df4`，53 个载荷文件核对成功；产物失效后须重建和独立验收，不把新包声明为原实测包。

| 范围 | 结论 |
|---|---|
| CLOUD_CI / REAL_DLL | PASS，#76；同上文件树 |
| REAL_BDS | PASS，实际独立 BDS 1.26.60.6 / LL 26.60.14 两轮启停、ABI、八模块、自检及卸载/重载、正常清理 |
| REAL_CLIENT（单一 PC） | 普通签到实际观察 95 两、10 声望、117 XP、纸×7；两次独立停服 LevelDB 副本中原物资槽位及指纹、总 XP 匹配，重连复查未新增钱包/XP/物资尝试 |
| 原单最终结算 | PENDING：原包裹仍 reconciling；Owner 独立证据复核未提交，不能宣称自动存盘结算或整笔完成 |
| 其余 REAL_CLIENT | DEFERRED_REAL_CLIENT：新手整包、满包及异常恢复、补签/连签、悬赏、安卓及真实双人等仍待验收 |

正式资产默认关闭，原服未动；本次合并不是生产验收、Release 或双人通过。私有日志、身份、回执和世界存档不上传。历史 [公开 Alpha #74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74) 仍为 `73223c5`。

## 2026-12-22 · 服主与玩家体验候选（PR #27）

[Windows #71](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848) 的 PR head 为 8f0628063a632045788476ba1b654c047080e3db，合入 main 的提交为 10b8fe060ec19174e357f65b8bf5586d4b625e87；已比较两提交，文件差异为零。仓库检查、Host 与八个内部模块编译、分类 SDK／领域／合成集成／真实 DLL／生产隔离测试、迁移演练（122 份）和两个发行候选包的校验均通过。

- [普通 Windows x64 包](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848/artifacts/17518872723)：默认只开 Core；可按服主指南生成离线普通钟预设。
- [八模块隔离包](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848/artifacts/17518383075)：用于新手路线与已配置的玩法联调。必须独立测试世界，不覆盖原服。
- [分类测试证据](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848/artifacts/17519286440)：以同次包内 build-info.json 的实际构建提交及校验文件为准。PR 包使用临时合并来源，不应替换成之后的文档提交。

本次没有执行真实 BDS 启停、认证玩家联机和发奖验收，也没有发布新的 Alpha/Beta。按[实服证据表](docs/ISOLATED_RELEASE_EVIDENCE.md)记录手机、双人、恢复与原单证据；旧 #58、#70 不为新 DLL 背书。

## 2026-12-22 · P0–P2 合并后的主线构建

[Windows #70](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50844488134) 由 `main` 合并提交 `58ff728c68fe85484296b03093dde28ecc6e7058` 触发。通过 Host 与八模块构建、实际 DLL 集成、生产隔离检查和 122 份迁移演练。

要验收该提交的钟表入口与发奖路径，使用这一批的[八模块隔离包](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50844488134/artifacts/17457208200)，不要混用下文 #58 的基线包或历史公开 Alpha。内层 ZIP 以带包校验文件为准。#70 未运行真实 BDS 启停或认证客户端，不是 PC、手机和双人奖励的验收结果，也不能为之后的候选提交背书。按[隔离服证据表](docs/ISOLATED_RELEASE_EVIDENCE.md)留存同一候选的结果。

离线复核已核对同批[普通包](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50844488134/artifacts/17456648716)和隔离包的带包校验文件、隔离清单对普通内层 ZIP 的绑定及隔离载荷 53 个文件。普通包可以通过新预设的只读预检；没有以此启动或改动服务端。

## 2026-12-21 · Alpha 验收基线

[Windows 构建 58](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50659335150) 通过 30 套自动化测试，共 300 组。121 份迁移的演练单独统计。分支提交 `474993b`、实际构建提交 `f822de2` 与 PR 合并提交 `e97b33c` 的 Git 文件树相同，均为 `7f988cf3cdec9afdd1730143f9138b7e620df02b`。

[八模块隔离产物](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50659335150/artifacts/17380087950) 的**内层 ZIP** 含 53 个文件，SHA-256 为 `76f70b19e1d071ad7270296adcde3b2cc3dc46e16c6908b2f5c17afe58070f66`。复用该包时按[构建指南](BUILD.md)核对摘要和清单。产物失效且无匹配副本时，记录缺失，不能把其他批次的结果记在本次名下。

**真实 BDS 双人验收尚未执行。** [环境与身份](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/6)、[签到](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/7)、[悬赏](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/8)、[首领](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/9)分别留证。

## 2026-12-20 · 26.60 构建与验证

查阅 [PR #5 的检查记录](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/5/checks)时，请先确认目标提交。PR 构建使用临时合并提交，下载包中的 `resources/build-info.json` 和同次构建的 `test-manifest.json` 应记录相同的构建提交。完整版本组合见[依赖表](DEPENDENCY.md)。

| 检查 | 已取得的证据 |
|---|---|
| 旧版 26.51 | [Windows #51](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50591581102) 通过 30 套测试，记录 300 组。仅适用于当次构建 |
| 26.60 迁移 | [#52](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50601505981) 编译失败，旧区块整体写入接口已移除。[#53](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50619963601) 编译失败，资源包查询需要完整的 `Core::PathView` 定义。[#54](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50621302604) 编译失败，宅地和随机落点改从玩家所在维度的 `BlockSource` 获取区块源 |
| 26.60 链接 | [#55](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50622574406) 发现 11 个不可用的原生符号。对应的身份、移动、药剂、命令、物品和掉落实服检查见[验收表](docs/ISOLATED_RELEASE_EVIDENCE.md) |
| 新版 Windows 产物 | 以目标提交的 Windows 任务、分类清单和隔离 ZIP 回读为准。未产出一致的清单与文件时请勿部署 |
| 本地数据库演练 | Python SQLite 3.55.0 在八个临时空库执行 121 份编号迁移，逐步回滚、备份还原、重放、重开与完整性检查通过。尚未验证历史玩家数据 |
| 本地离线工具 | 用临时样本验证版本、必需模块、资产开关、文件摘要及可执行文件缺失时的拒绝路径。预检未启动 BDS |
| 新版真实服务端与客户端 | 尚未验收。需复查天然铁矿的写入来源和区块卸载、风华资源包的来源及显示，再完成[隔离验收表](docs/ISOLATED_RELEASE_EVIDENCE.md) |

文档检查和 SQL 演练在原生编译前独立执行，不计入 30 套注册测试。执行方法见[测试说明](TESTING.md)。

## 早期阶段记录

以下记录按当时的代码和环境保留。

更新：2026-10-04。PASS仅用于真实已执行结果；PLANNED、NOT RUN、BLOCKED与失败必须保留。

当前 Phase 2 的实现、云构建和真实客户端验收单独记录在 [Phase 2 报告](docs/PHASE2_TEST_REPORT.md)。以下 Phase 1 / 1.5 历史记录不改写、不移用为新 DLL 的通过结论。

## 已验证的Phase1历史基线

| 检查 | 类型 | 结果 |
|---|---|---|
| BDS1.26.51.1/LL26.51.6基础启动与stop | 真实BDS | PASS |
| 最小EternalCore DLL/版本诊断 | 原生构建与真实BDS | PASS，完整重启回归通过 |
| SDK布局 | C11/C++20 Windows目标静态编译 | PASS；不代替动态调用 |
| SDK版本/结构/生命周期/unsupported | 独立C++执行 | PASS |
| 最小DLL导出/自检 | 原生DLL与真实BDS | PASS |
| Core事务域 | 独立SQLite/合成身份 | PASS，17组；严格编译 |

详细历史结果在docs/phase1-evidence.json。曾缺少SymbolProvider导致首命令崩溃，修复后两次实际启动/命令/停服通过。测试含C++异常注入和真实子进程_Exit恢复；不等同断电、硬件故障或原生玩家资产验收。

## Phase1.5验收门槛

| 检查 | 当前状态 | 证据要求 |
|---|---|---|
| 迁移布局后域实现与旧基线一致 | 已由本地回归验证 | 实现blob对照及17组执行 |
| Host与八内部DLL本地构建 | PASS，九个DLL完成编译/链接 | 本地clang-cl/MSVC ABI回归；终止交接新版Host已重编并完成真实复验 |
| 七个console测试 | PASS，本地真实执行 | CoreDomain、CoreApi、HostRuntime、ExampleContracts、ModuleArtifact、Config、SDKCpp |
| 模块版本/依赖/生命周期/错误回滚 | PASS，本地mock及真实模块DLL | 初始18组Host，首次交接增至20组，终止交接增至23组mock通过；新Host实际停服清理通过 |
| Host唯一LL插件/真实BDS | PASS，新Host两次完整运行 | 启动/诊断/手动停用恢复/重启通过；两次stop均明确cleanup PASS、无关闭错误、退出码0，无玩家 |
| Core/Module两套SDK契约 | PASS，本地C11/C++20布局及C++辅助验证 | 静态布局与console验证，不代替引擎动态验收 |
| 云CI与发布allowlist | PASS，实际Windows Release构建/测试/打包/上传 | run 37199429155，source 93dbe05e；39个包内文件、九DLL、两层摘要已下载核验 |
| staged/public树及祖先审查 | PASS，云CI检查161文件源码树；收尾163文件索引另行审查通过 | 私人Phase1祖先不发布；默认提交邮箱公开已获用户授权 |
| 原生玩家资产/能力链 | NOT RUN | 可信入口、授权撤销与真实客户端 |
| 业务/旧数据迁移/视觉 | NOT RUN | 各阶段用例和客户端效果 |

Phase1.5结果按实际产物补录，不能引用旧EternalCore DLL摘要冒充新Host验收。当前PASS覆盖本地构建、云端全部目标与测试、下载云产物的完整真实BDS生命周期。Phase1.5验收完成；Phase2身份、权限和真实资产实现仍未开始。

本地七个console的执行日志与九DLL构建receipt保留在artifacts，未将带私人路径的原日志公开。Host mock已从20组增加至23组，包含首次启动线程至服务器线程交接的限制，以及服务器线程仍存活时拒绝终止交接、线程实际退出后的逆序最终清理与永久禁止重新启用、缺少OS退出证明时拒绝和清理失败隔离。23组可执行测试已额外实跑通过；此处通过不代表公开typed引擎钩子或真实BDS停服验收。

本轮公开资料检查：合成服主fixture重跑17组通过；5个domain实现blob与本地Phase1基线相同；22份许可证文本/notice SHA与Git过滤字节验证、35份Markdown的34个本地目标检查通过。公开扫描自测9组、156文件暂存扫描通过；首次源码公开commit父链仅含无父的初始README，私人基线未进入该公开父链。

后续补查官方LL的libhat传递构建依赖，完整MIT文本与固定commit/归档摘要加入通知，许可证清单增至23项，原22项保持不变；新增文件须纳入下次暂存与公开树复核。

真实BDS首轮manifest将加载器误声明为插件依赖而被拒，修正后Core加载成功但Host因Load/Enable线程不同拒绝Enable。增加显式首次线程交接并重编后，BDS1.26.51.1/LL26.51.6的两次启动检查通过：plugins仅LL与Eternal，LL列表仅一个Eternal mod；Core内部服务features=0、健康检查通过；首次手动disable/enable/selfcheck通过；第二次完整重启后的检查通过，测试无玩家，服务器已停止。

前一次验收的两次stop进程退出码均为0，但rawlog复查发现LL关闭阶段在另一线程调用HostMod.disable，出现Wrong Host thread和停用失败。因此撤回当时仅凭退出码得出的完整生命周期PASS，旧产物停服阶段未通过。该失败记录保留，之后修复并重新执行真实验收。

终止修复：Runtime保留Windows SYNCHRONIZE句柄，finishStopAfterServerThreadExit只在WaitForSingleObject(..., 0)明确signaled后最终交接、逆序Disable/Unload，永久禁止Load/Enable；普通Disable仍保留线程检查。薄适配层在GamingStatus::Stopping且非绑定线程时只延后请求，typed leaveGameSync钩子在origin返回后才尝试实际完成，并以OS句柄核验线程退出。23组mock通过；SDK只补契约注释，布局不变。

新Host在BDS1.26.51.1/LL26.51.6完成两次完整运行：启动、手动disable/enable、Core自检和完整重启检查通过；两次stop均明确记录“EternalHost stop cleanup PASS; internal modules disabled and unloaded”，未出现关闭Eternal错误或Wrong Host thread，退出码均为0。smoke现在同时要求终止清理PASS和不存在关闭错误，不再仅凭退出码判定。无玩家，服务器已停止，features=0，业务接口仍关闭。

旧部分验收Host SHA-256为72bd3c5b36d45163d3cc2ac2e378f1bfc25a1959945aa8736aac88869453f216；本次完整验收Host SHA-256为4a4bef31d753fb07918b4d0fee4e7a4ea6475cb3e14d012e0844e4e6ccade9db，已复核本地DLL一致。选中诊断及结构化证据在docs/phase1.5-evidence.json。新结果仍不证明玩家资产、玩法或客户端体验，且不替代云CI。

云CI失败历史保留：37193348084在libhat Git下载阶段失败；37196149851选到通用expected-lite而缺LL指定重载；37197312986显示子构建无序缓存仍会选错同名配方。最终从两个固定官方归档生成同一配方树，主工程与子构建统一使用，实际XMake解析器验证三种缓存情形。93dbe05e的run 37199429155已完整通过，未修改上游业务或LL头实现。


## 云编译闭环与云产物真实BDS

[Windows Actions run 37199429155](https://github.com/JiangHanl/EternalWorld-LeviLamina/actions/runs/37199429155) 对 source `93dbe05eba4410b73c5c9ce27e16888949e49d58` 执行固定LLVM22.1.0/XMake3.1.1、LL26.51.6/BDS1.26.51.1、C++20/MD构建。Host与八模块九个DLL链接完成；15个SDK结构布局在C11/C++20编译验证，Core17组、Host23组、七套console及八个真实模块DLL的导出和Core生命周期通过。CI不启动BDS。

[Artifact 11302132760](https://github.com/JiangHanl/EternalWorld-LeviLamina/actions/runs/37199429155/artifacts/11302132760) 仅含安装ZIP与SHA256。下载后外层SHA256为`4446f01d9dbc8e8049c521a445947a7932efd5f53c06d81cd4a71f8d1607ffed`；安装ZIP为`085fa70f8dfb0b4ca7573c76c9d9e59c24bf1fc656c06c36bd513400d03242b4`，两者均实查一致。安装包39个文件，包括九DLL、manifest、配置示例、build-info与许可证；不含BDS、LL、世界、数据库、日志或PDB。记录的Artifact到期时间为2026-10-18T11:51:53Z，之后应重新构建。

下载包的九DLL部署到独立测试服务器后，两次真实BDS启动与停服通过；首轮手动disable/enable、自检、第二轮完整重启通过。两次都明确terminal cleanup PASS，无Host关闭错误，退出码0，无玩家，测试结束服务器停止。云Host SHA256为`c0e69f8818e997e4a4eb0c2de9bfc911ac1debc3f039c6839e18b05f4614d994`，与上面的本地便携Host摘要分别记录。详细证据：[云构建与产物](docs/phase1.5-cloud-evidence.json)、[真实BDS选中诊断](docs/phase1.5-cloud-real-bds-evidence.txt)。

仅更新验收结果的后续文档提交不重跑完整编译；本报告明确绑定上述已实际构建的source SHA。Release workflow已建立但未执行，没有创建正式或草稿版本发布。玩家身份、权限撤销、真实资产API和客户端玩法仍为NOT RUN，七个业务模块PLANNED且关闭。

## 后续必测

身份唯一/改名、OP与职司分离、打开UI后撤权、伪造/过期能力、金额/UTF-8边界、同作用域幂等、并发/busy、溢出、账本对账、故障前后恢复、outbox乱序、交付不确定、土地相交/保护、负载与真实客户端体验。Mock、独立测试、真实BDS和客户端结果分别记录。
