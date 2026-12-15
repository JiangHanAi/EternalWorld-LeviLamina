# EternalCommerce

PLANNED / NOT IMPLEMENTED

此 DLL 只提供模块描述符与安全拒绝加载的骨架。默认关闭，尚未提供玩法、UI、资产或数据库。

### 江湖集市：只读目录与报价

在 Commerce 私有数据目录放入 `market-prices.txt`，重启 Commerce 后读取。本文件不随发布包分发，不写入仓库。行格式为 `itemId unitMinor observedPlayerUnitMinor auditedRecipeCeilingMinor`，字段分隔为空格或制表符，可用 `#` 注释。金额按每件最小货币单位填入。未配置不显示报价；任何未知物品、重复行或不合规价格会关闭整份目录，不影响其他 Commerce 路由。

- `invoke commerce market`：列出有审核价的食肆、杂货铺、建材铺物资。
- `invoke commerce market <itemId> <数量>`：查询 1–64 件的金额，不扣款、不生成交付单。
- 售价必须高于正数的玩家交易参考价、运营者核验的合成回收上界和已知的直接收购上界。运营者应先核验自定义配方；代码不声称自动证明所有配方无套利。
- 系统售货的扣款、库存和物品交付须等真实 Host 托管链及 BDS 验收，当前没有使用占位物品模拟正式发货。

### 钱庄转账预览

`invoke commerce transfer-quote <amountMinor>` 只读，返回当前免税额、手续费及预计净额。实际提交时重新读取 04:00（UTC+8）银行日的剩余额度，不把预览当回执。

### 大侠商铺：货架和我的寄售

`invoke commerce stalls` 显示最近 12 个仍开放、已验证托管且不在支付对账中的挂牌；`stalls search <关键词>` 可按中文名称或物品 ID 搜索。`stalls mine` 仅显示本人最近 12 笔已验证托管的寄售记录。查询不公开卖家的内部标识、托管凭证或 NBT，不收费，也不派件。
