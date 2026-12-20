# Commerce 交付与核验

Core 的资产、角色变化不是物品。验证构建按 `eventId` 记录不可变的 Core 回执引用，提交后才 ACK；重放同一引用不会生成物品。事件冲突或存储失败走 retry，外层结算尚未提交时禁止提前 ACK。这里只保留引用，不复制余额或授权令牌。

## 持久交割基础（迁移 009）

- **寄售**：可信库存适配层确认物品已经托管后，调用域方法 `recordCustody` 保存托管凭据、卖家、物品、完整文本 NBT 和中文名称。玩家命令 `invoke commerce list <custodyRef> <priceMinor>` 只能引用自己的凭据，不接受自报物品与 NBT。同一凭据只允许一单，重放校验请求号与价格。没有托管凭据的旧单不能成交。
- **成交、撤销与过期**：`invoke commerce buy <id>` 与按单号唯一的 `consignment:<id>` 交付申请参加同一 Commerce 事务。结算拒绝或未知时不会发货。卖家可用 `invoke commerce list cancel <id>` 撤销。启用、挂单及检查待核验队列时每次至多处理 100 个到期寄售，跳过待结算订单；退还同样只进入待交付队列。
- **核验**：进程启动在接单前将遗留 `delivering` 转为 `reconciling`，不自动重发。Core 认证 Owner 用 `invoke commerce delivery queue` 查看首批待核验条目。原生交割在 `/ecore commerce-audit` 查阅精确尝试的校验码，并独立核对真实存档或真实重载结果。用 `invoke commerce delivery <id> <attempt> delivered|not-delivered <saveEvidenceRef> <attemptHash>` 记录决定；后者只退回待领取，不自动发放。核验记录包含操作人、请求、尝试次数、决策与唯一的证据编号；校验码并不证明玩家数据本身已持久化，旧尝试的校验码或用过的证据编号均不能处理新尝试。迁移隔离历史通知占位物和未经托管的旧交付，不允许通过核验指令重新发出。

## 隔离验证版原生入口（迁移 013、015）

- `/ecore custody deposit` 从本人已认证且符合游戏模式的选中物品栏捕获物品；不接收玩家自报的物品或 NBT。成功写入交割意图后才触碰实时物品栏。即使引擎返回了实时扣取结果，也要先核对存档，才能上架、归还或用于收购。
- `/ecore commerce` 私下查看本人的包裹与订单；原生领取需要空余背包格且明确确认，不向地面掉落物品。实时插入不等于已保存。正在复核的交割不能换号再领。
- `/ecore commerce-audit` 只允许经 Core 认证的 Owner 查看待核对记录。证据条目必须绑定当前准确尝试；旧校验码、旧证据条目、临时背包读数或客户端截图不能作为新的持久证据。
- 迁移隔离旧版未经存档核对的托管或交付。当跨库结果不明，保留原记录等待对账，不再触碰背包或自动补发。

## 原生包裹槽位线索（迁移 019）

仅隔离验证版：发放预检由 Host 锁定一个空背包格，Commerce 在同一 SQLite 事务中写入本次尝试号、槽位、空槽 SHA-256（字面量 `bds-empty-slot-v1`）与预期物品 SHA-256（服务器生成的 `bds-le1:` 编码，包括实际数量和物品内容）。提交前不触碰背包。随后 Host 只允许在同一个槽位仍为空且预期物品相同的情况下应用，不换槽、不自动重试。Owner 只读详情显示此线索；校验码也绑定该计划。没有计划的旧记录保持原状。槽位和两个哈希都**不是**保存回执。

## 原生托管扣取线索（迁移 021）

- 新托管只接受服务器原样序列化的整叠物品。预检与实际扣取均核对原快捷栏格（0–8）、当前选中格、物品类型、数量和完整编码。只清空原格，绝不跟随切换后的选中格。触碰背包后若状态不明，保留待核验，不补扣。
- 在实时扣取前，写入同一意图行的原格、原物品 SHA-256（含 `bds-le1:` 前缀的完整编码）和预计空槽 SHA-256（字面量 `bds-empty-slot-v1`）均不可改写。Owner 详情与尝试校验码使用这对线索；计划损坏时拒绝复核。旧行保留原校验码，不倒推计划。
- 原格为空也可能是换槽或转移。核验必须结合该次独立存档或重载证据，排除物品移位；不能凭两个哈希、内存结果或空槽本身认定扣除成功。未确认前仍不可上架、归还或收购。

## 边界与验证

目前是隔离验证构建的源码入口，不是正式服功能。引擎物品栏不与 Commerce 的 SQLite 事务共用提交边界；没有按尝试关联的引擎持久化确认之前，不能承诺自动完成或恰好一次发货。还需同一版本的 REAL_DLL、隔离 REAL_BDS 和真实客户端演练。验收至少覆盖空格/满包、重复输入、离线、意图入库后停机、引擎变更后但未证实保存即停机，以及存档重载后用同一条尝试证据复核。任何不明结果必须保留待核对，不能通过重发来验证。具体命令和保存边界见 [P3 集成说明](PHASE3_PLAN.md#native-inventory-working-batch-isolated-validation-only)。


### 保存证据的最低要求

固定 LeviLamina 26.60.14 的 [LevelStorage](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/storage/LevelStorage.h) 与 [PlayerDataSystem](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/storage/PlayerDataSystem.h) 能映射及读回玩家记录，但未公开逐玩家、逐尝试、带结果的持久化回执。读取接口文档不保证绕过 [DBStorage 待写缓存](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/storage/DBStorage.h)；[保存观察回调](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/storage/LevelStorageObserver.h) 与[批次刷新](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/storage/LevelStorageWriteBatch.h) 没有本项目所需的尝试号与持久化成功证明。不得把实时读回、全局刷新、客户端截图或进程内回调升级成证据。

操作员应在隔离世界、专用测试账号及可识别测试物品上，保留同一版本、同一世界和同一认证账号的关联、精确交割单/尝试号与校验码、实际来源/目标槽及独立的前后对照。流程需使用重新打开的同一份世界数据，重启后在任何新背包修改前确认准确槽位、物品指纹和数量；另保留独立证据编号及停机边界。不分享真实玩家记录，只记录必要的去标识摘要。若回放时相同物品可能来自别处、历史记录无可靠前态、存在其他物品移动或重载证据缺失，保持待核验，不做否定判断后重发。

### 独立 Boss 物资包裹（Commerce 027，隔离验证）

仅 Commerce 验证构建发布 Host 专用服务；不开放通用收件箱领取。取得实际原归因、本人资格、当前服主批准、准确隔离存档及一份原奖励准备单仍由 Encounters/Host 核验。写操作还要求操作员独立放在 Commerce 私有配置目录内的 `encounter-items-validation.tsv`，每行以 Tab 分隔精确存档标识、模板键、模板版本、原版物品键和数量。每种世界/模板/版本最多一条，限 64 条及 8 KiB。缺文件、重复、未知值或不匹配一律拒绝，不提供默认数据。仅复用已有安全普通原版材料类型、不含药剂、自定义数据或附魔，数量须匹配模板与私有规则且通过真实引擎栈限制。

核准请求先登记一个不能通过公用入口领取的原包裹。去重键是本人和原回合，不能靠重做准备单或重挑存档建第二包。混合资产奖励须先由 Host 核验实际原 Core 入账，Commerce 在同一耐久事务中固定原回执、槽位计划和本次尝试；纯物资不需要伪造 Core 回执。失败或结果不明时不自动重放。独立 Owner 保存审核继续沿用原有命令、尝试摘要及不得复用的外部保存证据；只读证明重新核对原包裹、当前尝试、前后槽位摘要与保存审核，不能凭在线成功认定已保存。未部署、未运行实服或客户端验证。
