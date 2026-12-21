# 模块开发

先阅读 ARCHITECTURE.md、API.md、ABI.md 和 CURRENT_STATUS.md。业务代码写入 modules/<模块>，只包含 EternalSDK 公共接口，头搜索路径为 sdk/JiangHuWorldSDK/include；只有 host/JiangHuWorldHost 接触 LL/BDS 适配。Core 的 domain/api 私有实现不能作为其他模块的头依赖。

1. 确定数据所有者和必要依赖。Core 不依赖业务；optional 缺失可降级，required 缺失须拒绝。不能用模块名/玩家名字授权。
2. 实现实际 Module ABI 的五个导出及静态 POD 描述符。ID、semver、ABI、依赖、能力和 PLANNED 标志必须真实；没有业务的桩不声明已实现能力。
3. Load 只验证配置/私有资源并绑定 Host 提供的实例上下文。Enable 发布本模块服务/订阅；Disable 撤销入口、停止回调；Unload 在回调排空后释放资源。失败须回滚已注册资源。
4. 所有跨 DLL 数据使用 C ABI。输出容量、UTF-8、整数范围、结构大小和版本均检查，异常不得穿越接口。
5. 资产请求只能使用 Core 为当前操作签发的能力。先持久业务申请，使用稳定幂等键提交；结果未知时查询/重放同一请求，不改键重新扣款。当前外部资产功能未开放。
6. 用相应测试验证依赖/版本错误、撤权/停用、重复事件、重启、故障恢复。目录和 DLL 可加载不代表规则/客户端功能完成。

Host 上下文与服务注册只约束正常模块实例归属，不能隔离恶意 DLL，也不能替代 Core 玩家权限。不要扫描其他模块的 data/config，读取其私有全局变量或绕过API写库。

不要保存 Load 参数指针；验证后可以复制上下文字段，但目录字符串、instance 和 Host 函数只属于本次绑定，Unload 后全部停止使用。描述符及依赖字符串使用模块静态存储。查询服务时同时检查返回表的大小、版本和所需函数；提供者停用后清除引用，再次启用时重新查询。

事件回调中的 EmEvent、topic 和 data 只供本次同步调用使用，稍后处理须先按已验证长度复制。订阅 user 由模块拥有，成功退订且当前回调结束之前不得释放。当前 Host 没有异步事件队列，并拒绝在分发回调内执行停用或卸载；回调应返回后再安排生命周期操作。Disable 须停止自身工作、撤销订阅和服务引用，Unload 才释放剩余资源。完整借用有效期见 ABI.md。

正常 Enable/Disable 和服务事件调用在绑定的服务器线程执行。最终停服是明确例外：Host 先用 OS 句柄确认该线程已退出，再在关闭线程反向 Disable/Unload，且永久禁止重新 Enable。最终清理只能停止自有工作、撤销接口与释放私有资源，不得继续访问已经退出的游戏线程或引擎对象。Stopping 状态本身不构成线程退出证明。

UI 页面由业务拥有，公共导航/组件契约统一，Presentation 渲染主题。取消/返回不得执行提交动作；打开页面后角色撤销，应在操作与提交时再次校验。真实颜色、图标、粒子与交互使用客户端验收。

提交前运行自身测试与 Test-Release，并更新对应状态/变更记录。新增依赖须锁版本/摘要、保存上游许可证并复核发布包；未经确认的复制代码是公开阻塞项。

Phase 2 服务发现须声明 Core 依赖和实际所需 capability；第一次查询包含本次 Enable 要使用的完整非零声明能力，后续可复用子集。Core 另外检查私人批准清单，描述符本身不授予玩家或资产权限。使用公开 1.3 SDK 的路由登记接口接收 Core 签出的 Invocation，再申请受限 Capability；不能查询 `core.native.*`、自报 actor 或复制测试专属 issuer。Invocation、arguments 和回调输出缓冲区只在本次同步回调有效；回调返回后不得再申请新票据。Disable 先停止接收新调用，撤销路由并等待本模块回调结束后才释放 user；Host 先撤销绑定的顺序也必须正确处理。当前生产 feature bits 仍为 0，正式业务不得用开发诊断入口降级执行。

后台消费者要求 Events 与 Audit 的模块批准，通过 Phase2Client 的 registerConsumer / queryConsumer / acknowledgeConsumer / retryConsumer 接入。consumer 与 delivery handle 不能持久保存；自己的投影和 eventId 去重必须原子提交，随后 ACK。EventBus 的 core.outbox.changed 仅提示拉取，不包含资产或身份，也不提供授权。模块必须在 Enable 注册并主动重放离线积压，不能只等待新通知。测试范例 tests/Fixtures/EternalTestConsumer.cpp 只读 SDK 与自己的 SQLite，不读 Core 私有实现。

验证模块和验证 Core 变体独立打包，不属于正式业务模块。新增模块应按 [TESTING.md](TESTING.md) 标注用例类型，生产 ZIP 检查不得含测试入口。开发阶段不要求人工客户端操作；真正客户端项目统一列入开服前清单。
