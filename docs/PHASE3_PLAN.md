# Phase 3：Commerce 实施与验收

## 基线与范围

绿色源码为 `aef8f1214b85e1ac3ebe4ecc0f2ce205a8393618`（SDK 1.3，Phase 2 DEVELOPMENT COMPLETE），云 CI 为 [37485499524](https://github.com/JiangHanl/EternalWorld-LeviLamina/actions/runs/37485499524)。Phase 2 的历史证据不改写；本阶段另写报告与证据。

只实现 `EternalCommerce` 模块的钱庄、转账税、伴礼、收购、寄售与物品交付。其余六个业务模块继续 PLANNED / disabled；正式资产 feature bits 仍为 0。Commerce 只能通过 `EternalCore.Phase2Api` 1.3 专属绑定与公开 EventBus 访问 Core，禁止查询 `core.native.*`，禁止自建权威余额、钱包或权限副本。

## 业务规则

以下为可公开摘要；最终数值与交互取 v3.3.3 产品规格及后续会话修订，开始实现每个子项前先复核完整规格，不把旧 JS 行为当作权威。

| 子项 | 规则摘要 | 落地归属 |
|---|---|---|
| 转账税 | 每日个人累计免税额度 1000 两，北京时间 04:00 重置；超额部分按 2% / 3% / 5% 内扣，最低手续费 5 两。税基达到 5000 / 20000 两时分别进入 3% / 5% 档 | Commerce 计算税费与每日额度，Core 执行最终转账 |
| 钱庄 | 碎银/银两展示、余额、存取/兑换入口；不做第二权威余额 | Commerce 页面与流程，Core 账户为唯一余额 |
| 伴礼 | 3—20 人、10 两起/份、最高 3000 两、2% 手续费、300 秒有效 | Commerce 持久化礼包与参与名单，Core 按名单执行扣款/入账 |
| 收购 | 收购配额/衰减与合成套利闭环审查，防刷与定价边界 | Commerce 持久化收购单与配额，Core 执行结算 |
| 寄售 | 并发购买、7 天退回、商品中文显示与 NBT 完整；同件并发只能一人成交 | Commerce 持久化寄售单与竞态控制，Core 执行钱款结算，物品交付走 Pending/Reconciliation |
| 交付 | BDS 背包不在 SQLite 事务内，不承诺 exactly-once；不确定时停止自动重发并保留人工核验 | Commerce 持有交付申请与 Pending/Reconciliation 状态，物品发放经 Host 引擎入口后回写结果 |

转账税是 Commerce 与 Core 协作的最小闭环，先实现它来验证“业务规则计算 + 授权 Core 写入 + 幂等回执”整条链，再扩展伴礼、寄售与收购。

## 数据所有权与模块边界

Commerce 只打开自己的私有数据库，表规划为：转账/免税额度记录、伴礼包与参与名单、收购单与配额、寄售单与竞态锁、库存申请与交付状态、正式资产回执引用。Core 仍是 coin 与声望的唯一写入者；Commerce 先持久化业务申请与幂等键，再通过经授权的 Core 接口申请结果，结果未知时用同一键查询/重放，不改键重复扣款。

依赖声明必须真实：Commerce 声明对 Core 的 required 依赖，并在首次发现时声明本次 Enable 要用的完整非零能力（Events、Audit 及资产/权限读写所需能力）。服务发现、Invocation 路由与后台消费者都按 [MODULE_DEVELOPMENT.md](../MODULE_DEVELOPMENT.md) 与 [Phase 2 契约](PHASE2_API.md) 执行，不复制测试专属 issuer，不自报 actor/module。

## 实施顺序（测试先行）

1. 编号 `001` 的 Commerce migration：转账/免税额度、伴礼、收购、寄售、交付与回执引用；验证 fresh / upgrade / 失败回滚 / 未知新版拒绝 / 备份，与 Core 迁移同样的单写入口和校验。
2. 纯业务域：税费分档与每日额度、伴礼手续费与名单、寄售竞态与 7 天退回、收购配额与衰减，全部用临时 SQLite 做 DOMAIN 测试，不依赖 BDS。
3. 模块 ABI：真实描述符（去掉 PLANNED 标志、声明 Core 依赖与能力）与五个导出；Load 只验证私有配置，Enable 发布服务，Disable 撤销路由/消费者，Unload 释放资源。
4. 最小闭环：转账税——Commerce 计算税费与额度，经 Core Invocation/能力链提交扣款+入账，保存回执引用，幂等重放不重复扣款。
5. 伴礼、寄售、收购逐步接入；寄售的并发购买与物品交付分别用 SYNTHETIC_INTEGRATION 与 REAL_DLL 验证。
6. 后台消费者：交付申请经 registerConsumer/queryConsumer/acknowledgeConsumer/retryConsumer 处理 Pending/Reconciliation；提交副作用与 eventId 去重原子化后再 ACK，进程中断后重放同 eventId。
7. 公开审计、稳定提交、GitHub Actions、两个 Artifact 下载核验、云正式 DLL 独立 BDS 回归。人工客户端不作为日常开发阻塞项。

## 事务与失败语义

所有金额增减经 Core 事务，保存 transactionId、幂等 key、payload hash、钱包、账本、审计、回执与 outbox 原子提交。Commerce 先落自己的业务申请和幂等键，再请求 Core；同 key 同请求返回原回执，同 key 异请求拒绝，不能先扣钱再创建可能重复的业务单。跨 Commerce 库、Core 库与 BDS 背包不是同一事务；物品交付只定义 Pending/Reconciliation，不确定时不自动重发。

寄售同件并发购买只能一人成交：在 Commerce 库内用单写事务 + 版本/条件更新决定成交者，失败方收到明确 CONFLICT，不出现负库存或双发。7 天退回按持久截止时间结算，重启后仍可查询。

## 验收分层

沿用 UNIT、DOMAIN、SYNTHETIC_INTEGRATION、REAL_DLL、REAL_BDS、CLOUD_CI、REAL_CLIENT 七类（见 [TESTING.md](../TESTING.md)）。前六类全部通过、云 Artifact 真实 BDS 回归通过后，Phase 3 才可标记 DEVELOPMENT COMPLETE；生产保持 PENDING REAL CLIENT，真实客户端项统一 DEFERRED_REAL_CLIENT，集中在 [开服前清单](../PRE_RELEASE_CHECKLIST.md)。

新增测试必须在 [test-suites.json](../tools/test-suites.json) 和 xmake/便携构建里登记分类，生产 ZIP 不得包含测试入口或验证变体。合成身份、临时数据库与真实 DLL 证明内部行为；只有真实认证 Player 才是线上身份来源。

## 回滚

Commerce 未启用或停用时不得写 Core 资产。停服后使用已验收的 Phase 2 ZIP 恢复 Host 与八模块；Phase 3 数据库保留原文件及编号迁移前备份，Phase 2 不认识新版 Commerce schema，不能用旧模块打开新版数据库。物品交付停止自动重发时保留人工核验入口。

## 2026-12-16：P3 收尾开发批次（待 CI 与实服）

- 钱庄：余额通过 Core 1.3 实时读取，不维护第二份余额。命令 `invoke commerce balance`；玩家正式菜单为“我的银两 / 玩家转账 / 江湖伴礼 / 富甲榜 / 钱庄账簿”。本批仅实现余额读取，不虚构榜单、账簿或存取货币协议。
- 收货行：迁移 007 为新报价单记录数量和类别。采用规格参考价下限，类别数量上限 crop=320、wood_stone=320、iron_ingot=64、mob_drops=160，UTC+8 日界；同类别全服已预约/完成的数量加本单超过 1280 时本单整体下浮 20%。只允许列入源码白名单的整批物品，原始金额型单据不得直接付款。保留取消、冲突与原键重放语义。
- `invoke commerce acquire <itemId> <quantity>` 创建不付款的报价单；`invoke commerce acquire-cancel <id>` 仅本人可取消；`invoke commerce acquire-approve <id> items-received` 仅 Core 认证 Owner 可在人工确认已接收实物后批准付款。Core 负责授权、金额、回执与审计；玩家不能自行指定价格或自行铸币。付款不明时保留原请求并阻止取消，不能自动换键付款。自动背包取物与可信交割仍需 Host 适配和 REAL_BDS/REAL_CLIENT 验收。
- 大侠商铺成交税按总价 5% 内扣（最小货币单位向下取整），不额外增加付款金额。待结算寄售不可被取消或过期退回。
- 正式资产 feature bits 不变；未实现完整伴礼领取与过期退款、系统售货、富甲榜、账簿、真实物品托管/交付。不得标记 P3 DEVELOPMENT COMPLETE，直到这些项和验收均满足。

## P3 集成候选：目录、回执与恢复

| 业务 | 本候选可验证的行为 | 开服前未完成事项 |
|---|---|---|
| 钱庄与转账 | Core 余额、本人最近 10 笔已提交流水、公开角色名富甲榜；UTC+8 04:00 免税额度重置、税率档位、5 两最低费及只读预览。Core 1.4 为向后兼容的可选读取扩展，不增加写权限 | 开服规模查询负载及手机菜单验收；存取/兑换须明确货币协议 |
| 江湖伴礼 | 新礼包与实际扣款回执绑定；领取登记限额、到期余款候选、Owner 授权入账和退回本金 | 经 Core 严格限权的托管账户、普通玩家自行出资、无人值守退款定时器及真实客户端流程 |
| 大侠商铺 | 上架仅认受信托管凭证；公开货架、关键词搜索和本人历史；购买并发、取消、七日退回及成交税 | 真实 Host 背包取物、跨重启托管和取件箱界面；旧占位挂单不能自动补发 |
| 江湖集市和收货行 | 只读、运营审核价目录和报价；收货配额、报价冻结和 Owner 收货后按原单付款 | 真实售货扣款与发货编排、自动背包收货和服务器实际配方审查 |
| 交付 | 持久事件去重不生成伪物品；未确认发货改为人工核验，按交付次数记录回执 | BDS 背包适配、断网/满包/重启时的实机验证、云 DLL 两轮真实 BDS 启停 |

迁移 008 与 009 不修改既有 SQL，升级前保留备份。正式资产 feature bits 仍为 0，不启用 Commerce，不标记 DEVELOPMENT COMPLETE，不改变后续六个模块的禁用状态。领域、合成运行时和正式 DLL 结果分别记录，不能替代真实 BDS 与客户端。

## Native inventory working batch (isolated validation only)

- `/ecore custody deposit` captures the selected survival/adventure stack from the authenticated connection. The bridge rejects stacks that cannot round-trip through the pinned BDS item serializer. It stores a non-listable intent before touching the hotbar and only issues a usable reference after the removal returns successfully.
- After recorded save verification, list with `/ecore native invoke commerce list <custodyRef> <priceMinor>`; withdraw a verified unused deposit with `... commerce list withdraw <custodyRef>`. Sales, cancellation and expiry feed the existing persistent parcel queue. Use `... commerce parcels`, then `/ecore custody claim <deliveryId>` with a free backpack slot. Claims never drop items on the ground and never accept item data supplied by command arguments.
- Intake and native parcel claims stage durable intent before touching live inventory, and report pending review even when the in-memory update succeeds. No affected item may be listed, released, or re-applied from an unreviewed transfer. A player with an unresolved live handoff cannot begin another inventory handoff.
- Core Owner opens `/ecore commerce-audit` or reads `... commerce delivery audit intake detail <reference>` / `... commerce delivery audit parcel detail <id> <attempt>`. Independently verify the exact mutation against the persisted server record or a real reload. Then record `... commerce delivery intake <reference> taken|not-taken <saveEvidenceRef> <attemptHash>` or `... commerce delivery <id> <attempt> delivered|not-delivered <saveEvidenceRef> <attemptHash>`. The local attempt hash identifies the current record only; it is not proof of durable engine storage. The external reference identifies one saved-record evidence entry, not a client screenshot, live slot query, or fabricated acknowledgement. Use distinct entry references even if several entries are under the same audit. No review modifies inventory itself. If verified evidence is unavailable or conflicting, leave the attempt pending.
- Migration 015 records each new native intake/parcel evidence reference and attempt hash atomically with its existing Owner decision; compares against the current attempt, never auto-resubmits a claim; and rejects reuse across both queues, including case aliases and references already used in historic saved-inventory reviews. Old reviews and paid orders are unchanged, with no re-attestation or new debit.
- Migration 013 preserves old receipts; legacy native deposits without saved-record evidence cannot feed listing, return, or acquisition, and older tried parcels go to reconciliation rather than being reissued. An existing paid order remains intact. Historical contradictions require manual remediation, not another player deduction or item issuance.
- Engine inventory and SQLite are not one durable transaction. Validation must include hard-stop boundaries and player save/reload before a production inventory feature may be considered; in-memory updates are not proof of a durable player save. The validation DLL alone offers this service, and the packaged production DLL has no inventory offer. No validation suites or real-server acceptance were run for this batch. The staged flow below is also isolated from production.

## System market checkout and trusted acquisition intake (working source)

- The operator's audited price snapshot is still required; no examples are silently active. An authenticated 60-second quote freezes item ID, quantity and price and creates a private order. The buyer repeats those exact values to confirm. Core's order-scoped debit consumes only the authenticated buyer's balance and replays the same receipt across native command retries; the private parcel is queued only after payment success. Host reconstructs an allowlisted vanilla stack with the pinned engine and refuses to overflow a full inventory.
- 查询原单用 `/ecore native invoke commerce market receipt <orderId>`。只认本人冻结报价及该账号的 Core 原支付回执，区分已扣款、已拒绝、未找到与无法核对，不受后续报价过期或库存审批撤回影响。
- 隔离验证中的已付款原单恢复（迁移 016）：Core 确认已扣款但没有取件单时，买家用 `... commerce market recover <orderId>` 登记原单和真实回执。当前认证 Owner 在核对后用 `... commerce market recover-approve <orderId> <receiptId> confirm` 确认。买家再次执行 `recover` 时重新向 Core 校验同一人、同一原单、冻结明细及同一已扣款回执；仅将原待结算记录与至多一个原取件单原子闭合。不扣款，不自动领物，不重发旧取件单。
- 隔离验证中的拒绝原单关闭（迁移 017）：买家先用 `... commerce market close-rejected <orderId>` 核对并登记同一原单的 Core 明确拒绝、零扣款回执。当前 Core Owner 用 `... commerce market close-rejected-approve <orderId> <receiptId> confirm` 确认精确结论。买家再次使用 `close-rejected`，重新获取同一份明确拒绝回执，记录不可重试的关闭状态。不得已有取件单，也不能同时申请已付款恢复；保留原待结算键与审核记录，不扣款、不退款、不发放。缺失、冲突、未知或已付款回执不能关闭。
- 普通 `market-buy` 不再重试未决原单的扣款，也不能移除原待结算记录。缺失或未知回执保留原单待核对，不登记已付款恢复或拒绝关闭。若崩溃发生在抵达 Core 前，可能需要另行人工对账；本功能不把“找不到”当作重新扣款的指令。
- Collection orders can attach privately owned native custody from the same requested item until the exact issued count is covered. An attached stack cannot be repurposed for consignment while the order is open or paid. Cancelling an unpaid order releases the reservation, so the owner can withdraw it. Owner approval remains required for acquisition payout. The old manual physical-receipt approval does not make incomplete attached stacks payable.
- The authoritative banking surface describes personal balance, transfer, gifts, ranking and ledger. A separate wallet or coin/item deposit and exchange protocol is intentionally not invented.
- Final acceptance still needs joint regression for all transitions, audited actual server recipes, and isolated real BDS/client verification before enabling the feature.

收货审批重试：同一 Owner 使用同一订单和审批模式再次调用时复用固定的订单结算键；原生请求号仍用于追踪本次操作。旧版本已留下但未完成的钱款请求仍保留原锁，不自动替换或由另一位审批者接管。需要核对旧单据时保留两边账本和原始回执。

### Save boundary for the pinned engine

In LeviLamina v26.60.14, [LevelStorage](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/storage/LevelStorage.h) exposes player save and storage flush requests without a correlated per-player transfer acknowledgement. Reading a slot or sending inventory packets is only a live observation. The validator therefore does not treat these as durable evidence and does not attempt a global flush per command. Automated safe completion remains blocked on a verified store/engine acknowledgement and isolated real-server crash/reload acceptance.

### 收货行原入账回执（仅源代码）

收货审批仍沿用原 Owner、批准方式、库存证据、报价和固定订单键，不扩大发放权限。新审批只有原请求收到准确的已入账回执，才把回执链接、收购完成和 Commerce 结算标记同一事务写入。原单账务不明时保留原锁，重复批准不会再次走 Core 增发；也不会在回执缺失时释放原锁、换人或换键。

- `/ecore native invoke commerce acquire-approve proof <订单号>`：原审批 Owner 可只读核验 Core 固定 Commerce 作用域和订单键中的原入账。Core 核对原交易、回执哈希、原请求、实际卖家、银两和分录；原确认方式 `custody` / `items-received` 由 Commerce 原锁的不可变摘要核对，历史 Core 收据没有该字段。
- `/ecore native invoke commerce acquire-approve recover <订单号>`：只有原单 Core 入账确证、原锁与报价完全一致、现有托管核验仍通过，才原子补记本地结算和回执链接。不调用 Core 扣款、增发或重放，不修改物品库存。
- 旧版 Core、旧订单键、回执缺失、拒绝或任何不一致都不是付款证明。只有隔离验证版的单独关闭入口接受一种确定的零入账拒绝，见下。不打开生产资产或回执开关；仍需隔离 BDS 及客户端验收。

### 收货行原单拒绝关闭（迁移 022，仅隔离验证）

- 原审批 Owner 执行 `/ecore native invoke commerce acquire-approve close-rejected <订单号> confirm`。只接受原请求为 `custody`、对应已核对且仍持有的完整托管，且 Core 对同一 Owner 和订单键保存了账本限额拒绝回执：原请求、卖家、金额、回执哈希与时间均须吻合，原交易不得有任何账本分录。
- 在 Commerce 同一事务内记录拒绝回执并关闭原单，保留原待结算键而非标记已付款。此操作不入账、不退钱、不直接改背包；卖家可在原托管流程下主动撤回，仍按包裹核验规则处理。
- 记录缺失、普通权限拒绝、非托管收货、已付款但未补记、回执矛盾或托管不齐全都不能关闭。不得换人、换键或借关闭重新执行原付款。

### 大侠商铺寄售成交补记（迁移 023，仅隔离验证）

- 原买家可用 `/ecore native invoke commerce buy recover <原寄售单号>` 恢复已实际扣款但 Commerce 尚未提交的订单。依原买家、寄售单及原结算键查 Core 成交回执，核对实际银两扣款与卖家按 5% 内扣后收到的分录；收据、定价或原托管任一不符即拒绝恢复。
- 核验通过才原子记录唯一原回执、寄售成交及原取件单。此过程不重新扣款、退款或领物；已经存在不匹配取件单或未能确认原扣款时保留原单。只处理有原持有记录及独立存档复核的原生寄售，不采用历史占位记录或非规范原单键。

### 江湖伴礼：原入账回执与止损校验

- 普通玩家在获准的 Core 隔离能力中出资和领取；Core 在原事务内记账，原自动到期作业退回未领本金，不退手续费。新扣款、领取与退款不依赖 Commerce 的历史编号伴礼表。生产能力仍未启用。
- 已领取但没看到回复时用 `/ecore native invoke commerce gift-claim recover <礼包号>`。只读原领取账号的同一礼包回执，核对出资与本人已入账分录；礼包到期退回余款后仍可查原入账，不会重新领取。
- 每次新领取或到期退款前，重新核对原始扣款、份数、手续费、原到期时间和全部已确认领取分录。只有剩余份数与实际入账记录相符才允许再领取或自动原路退回剩余本金。缺失、篡改或冲突时保留该份托管，不写退款回执；退款批次会向后继续检查其他礼包，下一轮再回到队首。异常不阻断其他模块的事件通知。

### 江湖集市原生购买面板（仅隔离验证）

- 生存／冒险模式下用 `/ecore market` 查看当前经 Owner 审核的货品，选择数量后冻结一张本人报价。面板展示物品、数量、总价、报价编号和剩余时间；查看、选数量、取消均不扣款。
- 单次「确认支付」只提交原报价的四项明细，复用 Core 原订单扣款和 Commerce 原取件单，不自动重报、退款或把物品塞进背包。断线、换会话、服务重启、表单或报价超时均需重新打开；报价和审批也由原交易再次校验。
- 结果不明时提示查看 `/ecore commerce` 或通过 `market receipt <原单号>` 核对原账，不提示再买。取件仍需空格及独立存档核验。旧文字入口保留，不启用生产市场或改动配方审核、报价与扣款权限。

### 大侠商铺原生寄售成交（仅隔离验证）

- `/ecore stalls` 列出其他玩家有独立存档复核凭证的整叠寄售，最多显示 12 个普通大小的托管条目，展示原物品 ID、数量和总价，不声称展示附魔和耐久。单项完整托管编码限定 64 KiB，仍以原始完整字节参与摘要，超限不由本面板成交。显式确认前不扣款。确认必须在同一真实玩家会话完成，原单号、货物、整叠数量、总价及托管摘要在原成交事务内重新核对。
- 成交沿用原买家向卖家的 5% 内扣转账和唯一原取件单；只有核验 Core 精确借贷分录及原回执，才提交这次表单的本地成交。原条款摘要随结算键持久化，恢复时也必须一致。扣款后遇到未知结果，原锁保留，买家用原 `buy recover <寄售单号>` 核对，不会另扣款。
- 不自动领物，不绕过背包保存复核；保留旧文本入口、不开放生产权限。价格、托管或已成交状态变化不会自动换货或提交另一单。

### 受控单批收购到账（Commerce 029 / Core 013，隔离源码）

1. 玩家用既有收购命令冻结同一北京自然日的报价，从 `/ecore custody deposit-acquisition` 提供恰好一整栈。此专用入口在真正碰背包前将收取计划绑定到当前独立验证的实际存档，普通旧托管不能升级为该入口。必须由 Owner 用独立存档或真实重载核验原选中热栏格已变为空格，并用原计划哈希登记当前 `taken`，不接受仅查看在线背包或没有精确格位计划的旧记录。玩家以 `acquire attach <订单> <托管凭证>` 绑定原栈。
2. 运营者先独立核对当前服务端配方、采集/收购路径、闭环盈利风险及批准数值；保存受控评估原件。当前 Core Owner 用 `/ecore native invoke commerce acquire-approve authorize <订单> <隔离存档ID> <真实评估文件SHA256> confirm` 封存原报价、评估哈希和存档证据。此命令不会付款，无示例或默认授权。
3. 在测试存档路径已被 `world-validation.json` 验证、普通隔离存档身份标志仍有效的前提下，额外在同一存档放置 `.eternalworld-acquisition-validation-id`，同时在 Host 的 `config/acquisition-validation-id.txt` 放置匹配同一 ID 的文本。启用 Core 专用隔离配置 `validationAcquisitionPayout`：`world` 是相同 ID，`grant` 是上述 Owner 封存命令回显的完整单笔 JSON，`cutoffMs` 是不超过批准后 1 小时且不超过当日结束的 Unix 毫秒截止。Core 在 Load 读取配置；改用 `grant: null` 和 `cutoffMs: 0` 后重启，在保留相同隔离存档前提下仅接收已入账原凭据核对。撤销上面两个标志会阻止 Host 进入流程。
4. 卖家本人在原隔离存档执行 `/ecore acquisition confirm <原单号>`。Host 先只查旧账和精确单笔许可；完整验证且未进入过 Core 时，才先固定本地历史尝试后执行唯一的 Core 窄功能入账。Core 不接收聊天输入的数量/金额，不授予 MoneyAdjust，以原托管、原报价、批准和订单键相互防止换号及兼容旧审批路径的重复支付。实际账本、原事务与回执引用一致才关闭本地同一原单。
5. 超时、断线、批准撤回或结果不明时，不能重新入账或自动解绑，原卖家只用 `/ecore acquisition recover <原单号>` 查 Core 原账并补记本地。没有可信 Core 回执即保留原托管和唯一尝试；不以“找不到”放款、退物或更换凭证。早先已封存但尚无尝试的订单仍能按本人旧取消流程撤回。

本批仅设计、实现单件原生链路，不声称任何实际服务端配方评估已完成，也不取代生产验收；不批量批准、不用演示配置部署、不通过内存读数推断存档成功。旧手工收货审批、拒付核验仍是原流程；不能用于已封存专用收购单。

### 无需玩家在线的七日寄售到期退回（Commerce 030，隔离源码）

- 专用隔离存档的 Host `config/consignment-expiry-validation-id.txt` 必须精确匹配实际加载存档的既有隔离 ID；不存在或变化立即停止自动扫描。寄售者使用 `/ecore custody deposit-consignment`，由 Owner 核验原槽位、独立存档和完整物品证据后，以既有 `list` 上架。只处理绑定相同实际存档、对账完整的原托管；旧未绑定寄售仍可由原卖家主动取消及按原流程核验，不推断存档来源。
- 使用服务器游戏线程节流，每 12 秒最多考察 4 个到期候选、最多散列 1 MiB 原物品。到期严格按上架时间加 7 天，与玩家是否在线无关；遇到损坏、异地或已占用的单据推进游标以免阻塞后续，重启从原持久状态扫描。
- 任何支付尝试锁均优先于自动退回，包括无法判断付款结果的原单。只在同一事务将原寄售标为退回、给原卖家登记一个复用原 `consignment:<id>` 来源的待领取包裹。不会写玩家背包、退款、生成新物品，或因为原包裹发放未知而再次入箱；原卖家仍通过本人交付和存档审核领取。


## 可复现物价配方审核工具

`tools/Audit-MarketRecipes.py` 为运营者的私有审核工具，不是正式价目表。输入完整、经人工确认的服务器有效配方快照及候选价格/物品价值上界；输出可被已有 SystemMarket 解析的 `market-prices.txt` 候选及 SHA256 证据报告。对每条配方按原材料和所有可能产物的保守上界计算：所有产物总上界不超过消耗原料总上界；每件系统采购成本必须严格高于其上界和实际玩家交易参考价；所有收货物品上界至少覆盖 v3.3.3 最高回收参考价。合成、熔炼、拆分、多个原料、返还容器及自定义配方均应录入。配方快照中无法表示的随机或特殊转换应保守展开或拒绝审核，不得略去。

```text
python tools/Audit-MarketRecipes.py --recipes <私有配方快照JSON> --policy <私有候选政策JSON> --out <候选价目表路径> --report <审核报告路径>
```

配方 JSON 顶层仅 `recipes`；每项 `id`、`inputs`、`outputs`，后两者为物品命名空间 ID 到消耗/产出整数数量的映射；随机产出按保守同时最高产出表示。政策顶层为 `potential_minor`（每物品整数最小货币单位上界）、`market`（物品 ID 到 `unit_minor` 与 `observed_player_minor` 的对象）。没有默认正式价格、自动审批、真实交易或安装动作；输出绑定实际输入文件哈希且拒绝覆盖已有文件。保守证书可拒绝一些安全定价，但通过的所列转换链不会产生正套利；缺失配方或虚假参考价仍必须人工拒绝，不能凭自报完整性替代正式服务器审计。Owner 仍需走原市场审批并审核最终精确快照。
