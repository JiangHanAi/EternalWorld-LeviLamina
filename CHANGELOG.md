# 变更记录

## 未发布 · 主插件和核心名称同步

- 主插件和安装目录改为 `JiangHuWorld`，入口改为 `JiangHuWorldHost.dll`，核心改为 `JiangHuWorldCore.dll`。同步状态输出、构建产物、预检和部署说明。
- `ecore` 与 `eternal` 命令、模块 ID、服务标识、原生导出和数据结构保持兼容。加载器的 `ll enable` 与 `ll disable` 要使用新插件名。
- 使用独立测试目录。部署工具不会自动搬迁、覆盖旧实例。原 Windows 构建 58 继续按原包验收。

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
