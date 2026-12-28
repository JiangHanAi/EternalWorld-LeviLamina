# 变更记录

## 2026-12-29 · [v0.1.0-alpha.2](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.2) 单一完整标准包

- 将 Windows 构建规范为一个完整标准安装包：Host 和八个业务模块、同批 SHA-256 与测试证据。隔离测试和早期验证夹具仍在 CI 内执行，不再上传或混入标准 ZIP。
- 同步中英文入口、服主安装及开发验证指南；标明历史 Alpha 与新主线的区别。保留 Core-only 默认和生产权限安全边界；未完成本版本真人、双人和安卓玩法验收。
- [Windows #83](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52354550442) 和[发布核验](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52359536746) 通过，发布源 `8836ad9`；公开资产含唯一 Windows x64 ZIP 与校验文件。

## 2026-12-28 · 核心可玩版（PR #29，纳入 Alpha.2）

- 普通钟／`/eternalmenu` 接通账号绑定电子手册、300 两原单及四件物资的整包入口。全部必需槽位在实际写入前预留，未确认结果不重新投递。
- 新增玩家普通签到原单继续／结案页面、历史原日补签确认与恢复、3/7/15 日连签预检／确认／结案及悬赏堂按发布版本和本人原单的领取／恢复。
- 保持生产默认关闭，不新增 30 日《江湖月帖》交付或自动存盘证明。合成验证、[Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684)、BDS 双轮与单一 PC 普通签到保存重载记录见[测试报告](TEST_REPORT.md)；其余客户端和正式结案未完成。
- [PR #29](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/29) 合入 main；原服及当时公开 Alpha #74 不变。

## 2026-12-23 · 公开 Alpha #74

- 发布 [v0.1.0-alpha.1-build.74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74)，对应 `73223c5`、Windows #74；普通包目录为 `Eternal`，包含同名 SHA-256 校验文件。历史 Alpha 1 保留。

## 2026-12-22 · 服主与玩家体验改进（纳入 Alpha #74）

- 新增普通钟表进入总菜单、签到原回执查询、商贸订单查询、活动报名券和服主离线体检／备份演练。
- 添加新解压普通包的离线钟表预设，默认只启用 Core 的策略保持不变；菜单支持白名单入口排序和部分页面返回，宅地拥有者及成员可查看私人边界预览。
- 新手四站串联现有手册、签到、免费驿站和第一条在期委托。登录内访问书签不发奖、不代办，仍遵循真实业务回执与权限。
- [PR #27](https://github.com/JiangHanAi/EternalWorld-LeviLamina/pull/27) 已合入主线；[Windows #71](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848) 全部通过。真实玩家、BDS 和双人发奖尚待验收，历史公开 Alpha 不变。

## 未发布 · 恢复永恒世界命名

- 项目统一使用「永恒世界 / EternalWorld」。插件标识与安装目录为 `Eternal`，宿主与核心入口恢复为 `EternalHost.dll`、`EternalCore.dll`。
- `ecore` 与 `eternal` 命令、八个模块 ID、SDK 服务标识、原生导出和数据库结构不变。
- 已发布的 `v0.1.0-alpha.1` 仍是当时的 `JiangHuWorld` 产物。新旧包请分开安装；工具不自动迁移旧世界或配置。

## 未发布 · 2026-12-20 · 八模块隔离内测与 26.60 适配

- 将服务端、LeviLamina、符号数据、编译器和 SQLite 更新到[依赖表](DEPENDENCY.md)所列组合。构建信息同时记录服务端与客户端版本、上游提交及三套 SDK 接口版本。
- 天然铁矿悬赏移除已不存在的区块接口挂钩，保留逐块写入、批量替换与区块卸载时的检查。风华资源读取显式引入 `PathView` 定义，保留资源来源校验。宅地与随机落点使用当前维度的区块源，只读取已经载入的区块。
- 通过玩家实体组件读取认证和移动状态，更新药剂登记、菜单重名、管理时钟与遗物掉落检查。26.60 不提供原生经验球合并返回值，暂停该项可选统计，保留经验球盘点和拾取核验。
- 补齐中英文入口、八模块依赖、接口版本、各域迁移和 P3–P10 交接说明。新增 `python tools/sync_docs.py --write` 更新标记区域，Windows 构建检查文档、版本锁及公开配置。
- 增加八个临时库的逐步迁移、回滚、还原和重放演练。隔离包附带[只读预检和实服回归脚本](docs/ISOLATED_QUICKSTART.md)。[测试记录](TEST_REPORT.md)区分云端测试和真实玩家验收。
- 常规包仍默认只启用 Core，生产资产开关保持关闭。旧版数据库和 DLL 不与新测试实例混用。

## Unreleased · Phase 3 Commerce

- `EternalCommerce` 从 PLANNED 桩升级为真实模块，声明 Core 依赖与能力，实现 Load/Enable/Disable/Unload 与 Core 服务发现。
- 五个业务域与编号迁移：伴礼（3—20 人、10 两起、2% 费、300 秒）、转账税（每日免税 1000 两 + 分档税率）、寄售（并发购买、7 天退回、NBT/中文名）、收购（每日配额 + 衰减）、交付 Pending/Reconciliation。
- Core 授权写入闭环：transfer / gift / list / buy 四条 Invocation 路由 + 交付后台消费者（register/query/ack/retry + eventId 去重）。
- 验证变体 `EternalCommerceValidation.dll`；生产 feature bits 保持 0，资产变更只在验证构建下经 REAL_DLL 测试。
- 23 组域测试 + 4 组 REAL_DLL 闭环测试，本地便携套件与云 CI 全绿。详见 [Phase 3 计划](docs/PHASE3_PLAN.md) 与 [交接文档](docs/HANDOFF.md)。

## Unreleased · Phase 2 实现与验收（DEVELOPMENT COMPLETE）

- 保留 Phase 1.5 源码与 CI 基线，创建本地保护标签；原历史报告不改写。
- 新增编号 002 迁移、稳定身份与显示名版本、独立职司权限、账户版本、持久拒绝回执及有限审计、每消费者 Outbox 与恢复。
- 保留旧 Core API 1.0 / Module ABI 1.0，独立 Core API 1.2 保留 1.1 前缀并新增可信 Invocation 路由；Host 私有认证接入不向业务模块公开，业务查询只返回绑定真实模块的专属上下文。
- Host 薄适配层复制 BDS 已认证 Player 输入并渲染 Core 验证表单；不通过名字、表单字段或原生 OP 授权。
- 新增 SDK、Runtime、Host bridge 与域回归；具体 PASS / NOT RUN 以 Phase 2 报告为准。生产资产继续关闭。
- SDK 1.3 云 CI 通过：八身份合成集成、真实 DLL 消费者/崩溃重放与生产隔离；两个 Artifact 已下载核验，云正式 DLL 通过两轮真实 BDS 生命周期回归；真实玩家验收另行记录。
- 真实服主完成资产/幂等/拒绝回执、公开 SDK 与过期页面验收；内部 91 组安全回归与真实交易后服务器恢复通过。临时 Fixture 已撤下、开发资产入口关闭；未取得证据的真实多账号/重连/消费者项目保持 NOT RUN。生产状态为 PENDING REAL CLIENT。

## Unreleased · Phase 1.5工程化验收完成

- 转为一个EternalHost LL插件与八个内部原生模块，统一公开EternalSDK C/C++接口；完成模块握手、依赖/生命周期、服务注册、同步事件传输和构建/Artifact流程。
- 本地九DLL、七个console、23组Host mock、17组SQLite事务域及Core/Module C11/C++20契约验证通过。
- Windows云CI37199429155对源码93dbe05eba4410b73c5c9ce27e16888949e49d58通过，生成39条allowlist、九DLL的Artifact；实际云产物完成两次真实BDS启动、停用恢复、自检、重启及terminal cleanup验收。
- 修复manifest错误加载器依赖、首次Load/Enable线程不同和最终stop换线程问题；停服验收要求明确cleanup PASS且无关闭错误，不能只看退出码。
- 云CI首轮37193348084因libhat官方依赖下载失败，固定官方归档及摘要后重跑通过；失败历史保留。
- 整理中英文入口、数据/ABI/安全文档与第三方许可证，清理公开树中的私人身份/路径；私人历史保留本地。
- 七个业务模块仍PLANNED且默认禁用，Core资产API返回UNSUPPORTED；Phase2和完整玩法未实现，尚未发布正式Release。

## 2026-10-04 · Phase 1本地基线

- 固定BDS1.26.51.1与LL26.51.6，隔离新世界，未导入旧玩家资产。
- 最小Core原生DLL及SDK版本/能力诊断完成真实加载、停用/恢复、完整重启与正常停服验证。
- 修复遗漏官方SymbolProvider导致的首命令崩溃；失败和修复保留于验收摘要。
- 独立SQLite域17组测试通过，包括可信主体作用域幂等、XUID/UTF-8边界、备份与子进程退出恢复。
- 域未接入真实玩家资产或外部能力链；此结果不能代替Phase1.5 Host验收。
