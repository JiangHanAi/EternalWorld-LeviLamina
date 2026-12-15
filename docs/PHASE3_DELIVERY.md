# Commerce 交付与核验（迁移 009）

Core 的资产、角色变化不是物品。验证构建按 `eventId` 记录不可变的 Core 回执引用，提交后才 ACK；重放同一引用不会生成物品。事件冲突或存储失败走 retry，外层结算尚未提交时禁止提前 ACK。这里只保留引用，不复制余额或授权令牌。

## 已实现

- **寄售**：可信库存适配层确认物品已经托管后，调用域方法 `recordCustody` 保存托管凭据、卖家、物品、完整文本 NBT 和中文名称。玩家命令 `invoke commerce list <custodyRef> <priceMinor>` 只能引用自己的凭据，不接受自报物品与 NBT。同一凭据只允许一单，重放校验请求号与价格。没有托管凭据的旧单不能成交。
- **成交、撤销与过期**：`invoke commerce buy <id>` 与按单号唯一的 `consignment:<id>` 交付申请参加同一 Commerce 事务。结算拒绝或未知时不会发货。卖家可用 `invoke commerce list cancel <id>` 撤销。启用、挂单及检查待核验队列时每次至多处理 100 个到期寄售，跳过待结算订单；退还同样只进入待交付队列。
- **核验**：进程启动在接单前将遗留 `delivering` 转为 `reconciling`，不自动重发。Core 认证 Owner 用 `invoke commerce delivery queue` 查看首批待核验条目。原生交割在 `/ecore commerce-audit` 查阅精确尝试的校验码，并独立核对真实存档或真实重载结果。用 `invoke commerce delivery <id> <attempt> delivered|not-delivered <saveEvidenceRef> <attemptHash>` 记录决定；后者只退回待领取，不自动发放。核验记录包含操作人、请求、尝试次数、决策与唯一的证据编号；校验码并不证明玩家数据本身已持久化，旧尝试的校验码或用过的证据编号均不能处理新尝试。迁移隔离历史通知占位物和未经托管的旧交付，不允许通过核验指令重新发出。

## 边界与验证

`recordCustody` 是域入口，不是面向玩家的提取命令。本批未接入 BDS 背包，不能自动扣取、发放或证明玩家已实际收货。真实接入必须使用 Host 的认证库存快照；持久化开始交付后才允许引擎副作用，结果不明进入人工核验。跨 SQLite 与背包不保证恰好一次。当前 REAL_DLL 测试只使用临时库中的合成托管数据，不能替代 REAL_BDS / REAL_CLIENT。
