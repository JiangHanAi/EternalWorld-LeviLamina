# 隔离服奖励验收卡：一条悬赏、一轮首领

这是一份**空白实测模板**，不是通过报告，也不是可部署配置。测试必须使用按同一构建源码生成的内部八模块隔离夹具、专用空白存档与两个独立认证客户端。不要把真实服目录、已领原单、账号标识、原始收据、录像或存档放进仓库。以下小额数值只为验证不同分项，默认不会生效。

## 0. 先准备（服主）

- [ ] 按 [八模块隔离测试指南](ISOLATED_QUICKSTART.md)建一个全新实例。记录候选 SHA、构建链接、内层 ZIP 的 SHA-256、BDS／LeviLamina／客户端版本。使用测试账号 A/B；服主可以是其中一位，但批准不能代替玩家确认。
- [ ] 两人都登录并重连一次，确认八模块都在、身份不同、本人表单不串号。存档、标记、Core 允许的奖励规则均由服主显式绑定同一个实际世界。需要重启时用正常停服。
- [ ] 在空白测试记录里填入测试日期、原单非敏感代号、每项前值与后值、独立存档/重载证明位置和失败原因；未跑的一律留「未验」。任何缺证或未知结果先只查原单，不使用原版发放命令凑样本。

## 1. 悬赏夹具：两个成熟小麦格，1 两 + 7 XP + 2 声望

使用本轮唯一键，例如 `commission-reward-wheat-sample`。在有内容权限的真实客户端，通过已有命令建立草稿，再用实际返回版本发布。用新测试周期，不改已发布版本、不在还没发布时先做行为。开始/结束为毫秒：日常须以北京时间 04:00 为界，间隔恰好 24 小时，不可用实际点击时间代替周期起点。

```text
/ecore native invoke content edit commission-reward-draft activities <唯一键> 0 daily mature-crop-harvested 2 <开始毫秒> <结束毫秒> 100 7 2 隔离成熟小麦验收 | 在专用空白存档收获两格成熟小麦。 | 隔离小额混合奖励测试
/ecore native invoke content edit publish activities <同一键> <实际草稿版本> 0 隔离复核通过
```

- [ ] 按 [Life 悬赏说明](PHASE4_LIFE.md#悬赏奖励原单015隔离存档)启用专用观察器与奖励观察；小麦使用 `.eternalworld-commission-wheat-id`。悬赏标记、受信测试存档和 Host 私有 scope 一致。只在验证 Core 私有配置的 `validationAuthorizedRewards` 为这一条发布键/版本加精确规则：`purpose=commission`、实际 world、`coinMinor=100`、`reputation=2`、准确周期和核准时间窗、`maxAwards=1`；不批通配和其他奖励。
- [ ] A 真人打破两处不同的成熟小麦格；同一坐标复种、未成熟作物、B 的操作不能替 A 完成。这里只测小麦；[#8 的天然/深层铁矿及替换来源检查](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/8)仍单独执行。
- [ ] 在「悬赏堂 → 本人已核验进度」读取实际锁定版本。本人用 `/ecore commission-reward confirm <唯一键> <锁定版本>` 确认原单。只有 Core 的原账增量可证明 1 两与 2 声望；经验还不算发放。确认后先重开**本人悬赏奖励状态**，应为整单未结算。B 看不到 A 的记录。
- [ ] 本人对同一私密原单使用 `/ecore bounty-xp confirm <本人原单>`。记录执行及在线准确增量，正常退出，独立重载原存档核对实际保留 7 XP，排除自然经验。服主按 Life 既有 `bounty-xp-audit saved-reload` 对原尝试提交真实两份证据。没有这份复核，整单仍未结算。
- [ ] A 用 `/ecore commission-reward finalize <本人原单>` 核验闭环。重新登录打开状态页：银两/声望与经验有原凭证、整单已结算；重复核对同一原单不得新增交易、经验或结算记录。纯 XP、纯钱包和迟到复核作为独立对照，不用重开同一钱包单。

## 2. 首领夹具：一个已批准回合，尾击资格 + 混合奖励

在 Encounters 私有 `bosses.json` 写一个唯一模板，例如 `reward-smoke-boss`，明确是否采用最后一击。示例只给运营者选型，不含真实键、坐标、存档路径或玩家；实体和物品必须分别经当前版本的敌对模板、普通原版物品白名单核准。以下值仅在测试服明确生效：

| 项 | 本轮建议值 |
|---|---|
| 版本 / 归因 | `revision=1`, `mode=final_hit`, `minDamageMilli=1000`, `minSharePermille=0` |
| 次数与期限 | `cooldownMs=0`, `claimWindowMs=3600000`, `maxClaims=1` |
| 奖励 | `coinMinor=100`, `reputation=2`，运营者明确批准的普通原版物资 1 件 |

- [ ] 按 [Phase 9 的隔离召唤](PHASE9_ENCOUNTERS.md#控制台隔离召唤仅源码)核验真实锚点、实际测试世界、私有世界标记和新的回合键。验证 Core 规则仅批准 `purpose=encounter`、真实世界、准确模板/版本、`100` 最小单位、`2` 声望、`scopeStartMs=scopeEndMs=0`、核准时间与 `maxAwards=1`。按 [物品政策](PHASE9_ENCOUNTERS.md#隔离首领物品与混合单)给相同世界、模板、版本、物品、数量配置独立 Commerce TSV 行；不要跨包复制验证 DLL。
- [ ] 专用服控制台显式 `ecore encounter-spawn` 一次。A/B 真实同场命中，用 `ecore encounter-audit <原回合键>` 查终态；只有被核验的尾击账号应符合该轮策略。查看「悬赏堂 → 本人首领奖励状态」；此处只读，不等于发奖。不结束引擎监测、不同步重复悬赏来凑资格。
- [ ] 由该账号从本人记录号执行原 `request-reward ... confirm`；服主分别执行 `review-reward` 和 `reward-decision ... approve`；该账号再 `prepare-settlement ... confirm`。批准/准备不能让余额或背包变化。保留同一份原计划、同一回合、同一账号，换人无效。
- [ ] 混合单只从 `/ecore encounter-item confirm <本人记录号>` 进入。缺少已核准空槽时不能写入物品；如已有钱账或写入未知，停止并查原单，不能再确认。核对实际银两和声望，记录背包准确目标槽位与物品，然后独立保存、重载并经 Commerce 复核。本人用 `/ecore encounter-item recover <本人记录号>` 查看原包裹。两个必要分项都有原凭证后，状态页才可显示整单已核验。
- [ ] 正常保存/停服、两人重连后再查询：不会重召唤、不重复发奖。模拟未知结果只核原单。命中同帧、箭矢、非尾击、取消/环境伤害、物品和钱包独立情形按 [#9](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/9)补验，不从这一轮推断为全部通过。

## 3. 记录（留空待实际观察）

| 阶段 | 领取前实测值 | 结束/重连后实测值 | 私有证据代号 | 结论 |
|---|---|---|---|---|
| A 悬赏原银两 / 声望 |  |  |  | 未验 |
| A 实际 XP 与原版存档 |  |  |  | 未验 |
| A 整笔悬赏核验；B 无权读 A |  |  |  | 未验 |
| 首领两人归因、实际回合 |  |  |  | 未验 |
| 首领奖励原钱包 / 确切单槽物品 |  |  |  | 未验 |
| 保存／重启后的原账与回执、无重发 |  |  |  | 未验 |
