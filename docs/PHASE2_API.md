# Core Phase 2 服务契约

本页描述当前实现，不代表生产或真实客户端验收已完成。验收记录见 `PHASE2_TEST_REPORT.md`。旧 API 1.0 的 96 字节函数表和 Module ABI 1.0 布局不变，旧资产 feature bits 保持 0。独立 `EternalCore.Phase2Api` 扩展至 1.8：保留完整的 1.1 至 1.7 前缀，最低发现版本为 1.3，完整表 344 字节；底层依然是稳定 C ABI。

## 公开服务

权威头为 `sdk/JiangHuWorldSDK/Core/phase2_abi.h`，C++ 包装为 `Core/Phase2Client.hpp`。请求仅携带 Core 签发的 CallerContext、Capability、不透明 PlayerId、requestId、idempotencyKey 和动作参数。请求头的 struct_size 表示整个 DTO 的大小。

| 接口 | 用途 |
|---|---|
| get_phase2_features | 区分已实现、开发验证、正式开放能力 |
| read_identity_v2 / read_roles | 已授权范围内的身份和角色快照 |
| check_permission | 当前主体、目标、动作的服务端权限判断 |
| read_asset | Money 整数分或 Reputation 整数点 |
| read_coin_leaders / read_coin_ledger（1.4） | 金额降序的公开角色名榜 / 本人已提交银两收支 |
| submit_mutation | 经 TransactionService 执行增减、转账、角色变更 |
| poll_receipt_v2 | 从持久记录还原结果，不能依赖进程内缓存 |
| read_outbox | 带权限和持久 cursor 的事件读取，不等同消费确认 |
| register_command_route / unregister_command_route | 为当前真实模块绑定登记和撤销受限命令路由 |
| authorize_invocation | 从 Core 签发的真实调用取得限定 Capability；不接受自报主体 |
| register_consumer / query_consumer | 以实际模块与本地 key 建立后台消费者，查询待消费事件与不透明 delivery token |
| ack_consumer_event / retry_consumer_event | 当前消费者与 delivery token 限定的 ACK / 持久重试；不能用猜测 eventId 跨消费者确认 |

正式能力保持关闭。开发资产命令和消费者测试需要独立的编译验证变体；正式 Core 拒绝 developmentValidation=true 与 validatedAssets=true，不能用配置解除隔离。公开示例两值均 false。内部验证完成可推进开发 Phase，生产状态仍受开服前清单约束。

## 原生接入与模块绑定

`core.native.ingress` 是 Host 私有协议，128 字节表，只供薄引擎适配层使用。所有通过模块上下文发起的 `core.native.*` 查询一律拒绝。业务模块不能取得 nonce，不能自造认证玩家或发行 Capability。Host 自己的 C++ 查询入口仍是可信内部接口。

Host 从实际模块描述符和 Enable 代次建立绑定；Core 将声明能力与私有批准清单相交，未批准模块默认拒绝。Host 提供协议上界，实际金额、权限、预算和主体授权仍由 Core 控制。服务返回专属函数表与上下文，不向业务消费者返回未绑定的公共发现表。

客户端发现服务必须明确请求本次 Enable 所需的非零模块能力。路由仅能由相应 CallerContext 登记。真实认证玩家执行 `ecore native invoke <moduleId> <routeId> <arguments>` 时，Core 向该绑定的同步回调交付 Invocation；输入参数不能指定 actor、XUID 或 Owner。公共授权接口从不可猜的 Invocation token 解析主体，再检查路线动作范围、当前角色、会话、模块代次、金额及预算。回调返回后不能再申请新票据；已签发票据继续受有效期与撤销检查约束。

默认 C++ 客户端不使用开发功能位。独立验证模块必须显式选择 DevelopmentValidation，Core 同时检查验证编译宏、私人开发开关和调用授权；客户端选项本身不提供权限。消费者要求 Core 私有批准与 Host 模块能力交集均含 Events 和 Audit，无需伪造在线玩家票据。注册与每次查询 / ACK / retry 仍校验 CallerContext、模块代次与 Core 实例；停止、撤销或重启后须重新发现服务和注册。正式功能位仍为 0，正式包不含验证模块。

后台消费者可持久保存本地 key 和 eventId，不可保存 opaque consumer / delivery handle 或函数表。自己的副作用与去重记录先原子提交，再 ACK；进程在提交与 ACK 之间失败时，Core 重放同 eventId，消费者去重后完成 ACK。EventBus 只提供通知；消费者离线、重复或乱序通知不会替代持久状态。实物交付仍非 SQLite 原子事务，本阶段不承诺物品 exactly-once。

兼容边界：保留 1.1 字段布局不等于旧辅助类二进制可直接运行。早期 1.1 `Phase2Client` 请求零能力并要求表大小恰好为 240，不能正确完成真实绑定。该辅助类须用当前 SDK 重新编译，显式声明所需能力；不为零审批请求增加授权 fallback。正常使用大小/版本检查的非零能力 1.1 C 前缀查询继续由 Host 验证。

Scope 包含模块、Core 实例、玩家在线会话、身份/权限版本、动作、目标、资产、金额和预算。授权票据使用系统随机源，最多有效 60 秒，使用 Core 的单调时钟。Role 撤销、断线、模块停用、Core 停用和过期均在执行入口重新校验。名字只作显示和无歧义目标选择；Owner 不通过名字或 OP 判断。

Host 与模块在同一进程，这不是恶意 DLL 的内存沙箱。运营者仍须只加载可信原生代码。

## 事务与审计

Money 使用 100 分 = 1 两，Reputation 不可转让。请求由 Core 规范化后计算 payload hash，作用域绑定真实 actor 与注册模块。同 key 同内容重放原 Receipt；同 key 异内容返回 CONFLICT 并保留原记录；执行前的当前授权仍然必需。

拒绝请求不写资产账本或成功 outbox。已识别主体的高价值拒绝形成持久拒绝回执；无可信主体时只写有限拒绝审计，不虚构玩家。详细拒绝 Audit 按 actor/module/action/UTC day 限制为 64 条，并持久聚合总数，避免普通错误无限增加详细记录。

成功事务原子写钱包、账本、Audit、Receipt、Outbox。投递至少一次；消费者按 consumer/event 去重，失败或离线保留重试状态。EventBus 广播只含事件 cursor 和 Core 实例版本，不能广播私人身份、余额或授权票据。publish 成功不视为消费者已经确认。

Pending/Reconciliation 仅为后续实物交付契约草案。BDS 背包不在 SQLite 事务内，本阶段没有物品恰好一次交付。

## 配置与生命周期

活动配置位于 `Eternal/config/core/core.json`，公开模板是 `core.example.json`。Owner 为私人稳定 XUID，禁止上传；新测试库从零开始，不导入旧玩家经济数据。没有 Core 配置时只提供健康诊断，不推断首位玩家是服主。配置错误、Owner 不一致或未知数据库版本拒绝启动。

Disable 先关闭适配入口、撤销上下文/票据/路由/待处理表单，再回收服务和订阅。重新 Enable 必须重新发现服务和绑定代次。可信引擎调用持有 Host 的回调保护；回调尚在执行时拒绝重入停用或卸载。原 Phase 1.5 的服务器线程与终止清理限制保持不变。

## 1.4 钱庄只读投影

- 1.3 服务继续支持原功能。SDK 最低发现版本仍为 1.3，旧表调用新增入口返回 `EC_UNSUPPORTED`。声明 1.4 的表必须提供完整的 312 字节及两个函数指针。两个接口都使用已有 `EcPhase2AssetRequest` 和调用者持有的定长输出，不跨 DLL 分配内存。输出不足、版本不符或返回计数越界时不得使用结果。
- 两个入口都要求当前登录玩家针对本人申请的 Money / ASSET_READ 票据，Core 校验身份、代次、权限和特性门。即使 Owner 获得了他人的余额查看票据，也不能读取他人流水。富甲榜还要求 PlayerRead、身份读取权限和 Identity 特性。生产特性位仍为零。
- `invoke commerce rich-list`：最多 10 位，按 Core 中的 coin 余额降序，同额以内部 UUID 稳定排序。仅输出已登记的公开显示名，不返回余额、UUID、XUID 或其他标识。旧档未登记有效显示名的玩家暂不入榜；同名玩家不合并。显示名以长度指定 UTF-8 字节数，不依赖 NUL。
- `invoke commerce ledger`：本人最近 10 条已提交的 coin 分录，按记账次序从新到旧。只返回时间戳、增减额及该笔之后的余额；不返回交易对手、原始业务原因、回执或全服流水编号。Commerce 按 UTC+8 和两位小数展示。拒绝回执、幂等重放及声望变化不产生额外银两分录。
- 两条命令均不接受玩家参数，不查询 Commerce 缓存。本批是只读命令，不代表客户端钱庄菜单、存取或兑换协议已完成。

## 1.5 原生伴礼托管

1.5 在 312 字节 1.4 前缀后追加一个函数指针，合计 320 字节。SDK 仍接受 1.3 最低发现版本；老服务对新托管入口明确返回不支持，不降级到通用增发或扣款。入口绑定真实 Commerce Invocation、原始 `gift` / `gift-claim` 意图和在线主体。Core 持有托管本金并负责自动过期退款，生产开关保持为 0。详见 [江湖伴礼](PHASE3_GIFTS.md)。

## 1.6 系统商店本人扣款

1.6 在 320 字节 1.5 前缀后追加 `submit_market_debit`，接收 Commerce 绑定与当前原生 Invocation token，不接受模块自行提供买家、付款对象或金额。Core 只认 `market-buy <orderId> <itemId> <quantity> <confirmedTotalMinor>`，必须来自仍在线的认证本人，并在 Commerce 绑定限额及余额内。此路线不授予普通玩家通用钱款调整权限。

Commerce 负责核验并冻结已审核的商品和定价，加上买家本人确认，持久化订单后才可扣款。以认证买家和订单号确定扣款幂等键，同单同商品/数量/总价返回首次 Core 回执，同单不同内容拒绝；每次原生命令的新 request ID 不会再次收费。钱包、分录与回执由 Core 同事务提交，背包交付另行处理。未提供通用退款或发款接口。正式功能位保持 0。

## 1.7 原系统商店扣款回执（只读）

在 328 字节 1.6 前缀后追加 `read_market_debit_receipt`，合计 336 字节，最低发现版本仍为 1.3。只认已认证本人在 Commerce 发起的 `market receipt <orderId>` 或隔离验证中的 `market recover <orderId>`、`market close-rejected <orderId>`，Core 从当前会话取账号和订单号，以原扣款幂等键查持久事务，核对同一商品、数量、金额及原收据完整性。调用无买家选择、无可写 grant、无重放与无余额扣减。

无事务时返回 `EC_NOT_FOUND`；存在且一致的记录按 `EC_OK` 加 `COMMITTED` / `REJECTED` 返回原回执标识，拒绝状态下扣款额为零。读库失败、缺失回执或原报价不一致与“无事务”不同。仅用现有系统商店隔离门，不增加生产功能位，该 ABI 只读，不负责关闭订单、建立取件单或发货。

## 1.8 原收购入账回执（只读）

在 336 字节 1.7 前缀后追加 `read_acquisition_credit`，只对当前认证 Owner 在 Commerce 的 `acquire-approve proof <id>` 或 `acquire-approve recover <id>` 调用有效。Core 从真实会话获取原审批人和订单号，不接受外部提供的账户主体或幂等键。查询只比较固定 Commerce 作用域下已提交的原银两 ADD、原报价卖家与金额、回执和关联的持久分录；返回原回执编号、原 request ID、完成时间和金额，不返回余额、不发授权、不重放写请求。缺失、原拒绝、内容/哈希冲突均不提供已入账证明；旧接口不降级到付款。原审批方式属于 Commerce 的不可变本地记录，由 Commerce 单独比对。沿用现有 receipts feature 门控，生产位保持为 0。
