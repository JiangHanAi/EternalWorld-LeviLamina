# Phase 4：Life 首入、签到与进度切片

## 2026-12-28 · 核心可玩版菜单（PR #29）

主线已有本人新手整包入口（账号绑定电子手册、300 两与四项独立物资）、普通签到续结、补签原日确认及恢复、3/7/15 日连签预检/确认/结案。表单调用原 Host 私有路由，保持真实认证、原单、当前隔离存档及独立授权。未核验的资产保留待核，不能自动发第二笔；电子手册不冒充物理原件。30 日《江湖月帖》仍未开放。后文逐阶段记录属于历史的实现边界；最新验收及仍待核验的项目见 [测试报告](../TEST_REPORT.md)、[行囊](STARTER_ITEM_PICKUP.md) 和 [安装指南](SERVER_QUICKSTART.md)。

**状态：IMPLEMENTING。** 默认模块配置仍关闭 Life；整个 Phase 4 不可标记 DEVELOPMENT COMPLETE。上线前先确认 Host 私有桥保护与调用点，再做 Windows、BDS 和真实客户端验收。Core 仍是银两和声望的唯一权威；Life 不申请任何资产变更权限。

## 入口与持久化

- Life 的有效调用者只能从已认证的 Core Invocation 取得本人身份，不接受玩家标识参数。运营者显式启用 Life 时，Core 私有批准仅需 `core.player.read.v1` 与 `core.transaction.reputation.v1`；公开配置不默认放行。
- `/ecore native invoke life profile` 查看本人引导、当前周期签到状态、已记录的累计 XP 与已结算连续签到；`welcome` 只确认引导，不当作首次登录证明。
- Host 专用 `life.native.ingress.v1` v1.0 在成功获取可信 Core 登录结果后接收稳定 PlayerId 和 created 标志，不传 XUID、会话票据或昵称。Host 必须在普通模块查询入口拒绝 `life.native.*`。仅 created=1 可按玩家唯一键记录一份新手行囊计划：300 两、8 面包、16 火把、1 木剑、1 皮靴和 1 手册。旧玩家、重登、重生和改名都不会直接发包；计划本身不是玩家已提交的申请，仍不结算。Core 006 只为迁移后真实创建的账号记录来源；若 Core 已创建而 Life 尚未登记，后续可信重连会按原始首次登录时间恢复同一计划。迁移前旧玩家仍不补猜来源。
- `/ecore native invoke life check-in` 为当前周期写入一条待结算登记和私密回执；同一玩家重放既不会重复建行，也不会刷新待发数据。轮换按服务器 UTC+8 的每日 04:00 和周一 04:00 动态计算，重启后可直接计算当前周期，不清空历史。按规格冻结 80–160 两、60–120 XP、10 声望与一项奖励计划；物资池目前均匀抽取，药剂仍保存原逻辑计划标识，隔离领取按下文的确切原版变体核验。未结算不计入连签、累计或成就。
- `/ecore native invoke life makeup-window <1..7>` 仅查询断签窗口并拒绝已经登记的日期，不扣 150 两，不写已签到记录。补签和里程碑必须通过后续持久化结算，含本人同一历史原日防重放、补签里程碑不发额外银两。产品规格中的单日基础金额、盘缠池、补签成本及补签不得产生净收益需在开启前联合校核。
- /ecore native invoke life progress 只显示本人当前仍开放、已经落盘的悬赏进度，标题使用首次可信行为绑定的内容版本。撤回不删除历史，但从当前进度屏隐藏。旧的不绑定 Content 的规划记录不进入玩家进度。首批仅支持敌对击败。
- `/ecore native invoke life titles` 给出 v3.3.3 称号门槛及价格，若 Core 允许合法读取则展示本人声望和知己上限（30/50/80）；Core 正式资产读写开关未改，关闭时只展示规则，不伪造资格。免费默认称号可在启用了 Presentation 的本人档案中查看；这不开放称号/风华购买或装备。

Life 私有库 `life.sqlite3` 使用编号迁移 001–017 和持久玩家键；拒绝他库和未知 schema，不自动重置玩家数据。新手及签到计划仅以明确“未发放/未结算”显示。不得直接编辑 SQLite 字段使其看起来已结算。

### 首登计划崩溃恢复（Core 006）

Core 在首次真实创建稳定玩家和零值账户的同一事务保存原始首次登录时间。迁移不为旧玩家推断来源，不从昵称、现有资料、客户端 UID 或登录次数造新首登记录。Host 在已完整认证、世代匹配的当前游戏线程通过两侧受护首登服务传递原始事实；Core 查询还要求当期私有 ingress nonce，旧连接、错误身份或错配的事实不转交。

若 Core 完成、Life 未写或未加载，之后重连会读取原事实并补建该玩家唯一的行囊计划，不需要玩家先登记新申请。若 Life 已有计划，重放只读，不重写计划、回执、电子手册或银两记录。两侧版本混用只沿用旧协议当场的真实 created 信号，不给迁移前账号补发计划。找不到来源、架构不匹配或其他错误不会被解释为可发资产。此恢复只补计划，不确认引导、不提交申请，也不发银两、物品或手册。待 Windows/BDS 验收覆盖 Core 提交后中断、重启重连、反复重连、旧玩家及身份错配。

## BDS 玩家表单：江湖档案

游戏内命令 /ecore life 打开本人的原生 SimpleForm。菜单读取 Life 的实时签到状态，提供本人档案、入门阅读确认、今日签到登记、过去 1–7 天的补签资格只读查询，以及已落盘的悬赏进度。另有本人新手行囊状态和待结算申请。没有公开玩家选择、代签到、实际领取奖励或一键操作多个账号的入口。

每次进入页面或确认操作都重新校验真人完整认证、同一稳定 PlayerId、当前连接世代及 Core 实例，打开两分钟后失效。点击登记须再次确认，使用服务器固定路由与表单当时展示的周期，若已跨北京时间 04:00 服务拒绝改写新一天。动作确认按钮只消费一次；重开／重试仍由 Life 按玩家和周期去重。关闭、过期、换人或重连的表单不会执行动作。

表单调用已有的 Life/Core 鉴权路径，未新增资产权限；没有发放行囊、签到奖励、扣除补签费用或发放悬赏奖励。默认配置不变，Life 不可用时只给出错误，不伪造数据。待完成 Windows 构建、BDS 实机与真实玩家表单验收。

### 本人今日签到：冻结回执的核验与连签

打开 `/ecore life → 今日签到` 查询当前周期的登记、待结算或已结算状态，以及 Life 数据库计算的已结算连签天数。服务器按北京时间 04:00 切换服务日。当天没有结算时，显示从昨天连续的已结算天数；当日仅登记、部分奖励已核验或证明尚未齐全都不会增加连签。

- 普通江湖档案在本人同一连接的确认中使用服务器选出的精确私密回执，不接收玩家、金额、物品、经验或证据参数。结算操作只检查同一冻结原单，不代发或自动重试奖励；客栈快捷表单保持只登记。本批改动需与隔离账本最终核验入口配套。
- 只有最终核验确认原回执已经结算后才显示成功，并重读 Life 的状态与连签；重读失败或服务日已变化时不猜数字，提示重新打开。已打开窗口仍锚定原回执，不会自动换成新一天的申请或发奖。证据不齐、隔离开关未启用、物资未支持或回执不匹配时，不提示成功。
- 尚未构建或在 BDS、手机端验收。待核验真原单、部分证据、回放、重连后旧表单、服务日切换及连续天数；不处理补签、里程碑或悬赏奖励。

## 新手行囊：本人申请与私密回执 005

在 /ecore life → 新手行囊可查询是否有可信首登计划、是否读过引导，以及本人申请的待结算回执。已核验且明确确认引导的玩家可打开确认页提交。两次确认用途不同：读引导不授予资格，登记申请也不是领到行囊。取消或关闭确认页不写库；界面沿用当前真人认证、同一连接世代、Core 实例和两分钟时限。

命令入口为 /ecore native invoke life starter-status 和 /ecore native invoke life starter-claim confirm。身份始终来自 Core 自身的已认证调用授权，不接受玩家 ID、物资、资格或结算参数。仅已有可信计划且完成引导者可获回执。Life 在同一 SQLite 写事务内核验状态，持久保存计划版本、提交时间和随机 128 位回执；每名玩家只能登记一次，重连、改名、重复确认及重启后都返回同一现存回执，不会生成新行。005 从空的申请表开始，不把原有资格、迁移玩家或引导阅读自动视为已申请。回执仅是本人查询的登记参考，不能用来转让、兑换或向其他玩家查询。

这段 005 申请逻辑自身不发放银两、背包物品或经验，不对缺失记录反推首次登录资格。后续独立步骤处理隔离银两、普通物品和电子手册，均不将申请登记标为整包结算。

### 账号绑定电子手册 011

- 玩家经 Core 首登验证、确认阅读引导并提交 v1 行囊申请时，Life 在同一个事务中写入一份不可转让的账号阅读权。持久表以玩家为唯一键，且通过原申请复合外键固定来源和版次；没有背包物品、兑换码、发放数量参数或向别人转让的接口。
- 本人在 `/ecore life → 我的入门手册` 可查看三个独立章节：私密回执与个人计划、行囊交付核实、服务器规矩与帮助。点击章节时 Host 重新经 Core 本人接口授权，Life 检查账户和原申请。可以重连后重新打开；更换玩家或拿到别人回执不能读取。公开 `/eternal handbook` 不受此规则限制。
- 升级前已登记的可信 v1 申请可以在同一页明确选择绑定，对应 `life starter-handbook attach`；此操作不补登新申请、不重新抽发物资。迁移不把普通旧玩家、已读引导或缺失原申请的资料推断为有权。重复绑定返回已有版，不改发行时间。
- 这是有效的数字阅读权，不是原生背包手册。自定义原生物品、掉落/转移/死亡事件保护和原生手册交付仍未实现；不使用普通书或原版书冒充。银两、普通物品、整包结算状态均不由这个入口修改。仍待 Windows、BDS、真实玩家和跨会话复核。

### 江湖手册物理原件：仅核验后打开

`/ecore handbook-compass` 读取本人当前选中的主手物品；在固定引擎实际收到主手使用事件时也可打开。入口只读，需真实本人会话、原始新手申请及账号已有阅读权、同一隔离存档、普通 36 格背包中唯一同序号一件，以及服主已取得的原始和独立重载证据。角色转移、普通/仅改名的罗盘、重复序号、缺证据或快照不一致一律不打开。表单每次跳转重新验证同一会话和原件；公开内容和绑定电子版始终保留原入口。

仅在实际隔离存档内可私配 `config/life/handbook-native.json`：`mode=isolated-test`、实际存档绝对路径 `storage_path`、非零 32 位小写十六进制 `world_instance_id`，并核对该存档下 `.eternalworld-handbook-native-id`。原件数据来自引擎读取，不来自命令。其 `EternalWorldHandbookOriginal` 数据含字符串 `edition=1` 和确切 `world/player/claim/serial`。实际原件还必须是原版基础指南针、单件、原生背包锁定且原生物品死亡保留查询为真。不要求固定放在首格，也不写任何库存。

运营核验材料放在仅服主可写的 `config/life/handbook-originals/<Core 玩家ID>/`。需要原始 `issue.nbt`、独立重载 `reload.nbt` 两个真实 `SaveToDisk` 的二进制导出，以及两份不同的 `issue.trace`、`reload.trace`。私有 `approval.json` 的确切字段为：`mode=owner-reviewed-isolated-original`，四个 32 位十六进制 `world,player,claim,serial`，`stack_sha256,issue_trace_sha256,reload_trace_sha256`，以及先后发生的 `issued_at_unix_ms,reloaded_at_unix_ms`。程序核验文件、摘要、身份和逐字节一致性，不代替服主审阅证明过程。仓库不提供任何造好的物品、假回执、预配开关或写入存档工具。

固定 [LeviLamina ItemLockHelper](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/item/ItemLockHelper.h) 的读取能力只证明当前原件配置；不能以此当作所有交易/外部容器、死亡保留、跨重启的实机验收。[Bedrock ItemLockMode](https://learn.microsoft.com/en-us/minecraft/creator/scriptapi/minecraft/server/itemlockmode?view=minecraft-bedrock-stable) 与行为验收需分开。此次不发行、不补发、不覆盖或删除任何格子，未验证世界中保护拦截路径。

## 签到登记回执 006

玩家确认今日签到后，Life 在同一 SQLite 写事务里核验已写入的普通签到计划并为本人、本周期保存一个随机回执。只接受实际登记时间属于同一 UTC+8 04:00 周期、状态尚未结算且与既有奖励规则逐项匹配的计划。回执冻结原始登记时间、计划版本和完整奖励向量供未来核对；回执绑定后不能改写原计划。已结算记录不补开待结算回执，006 不追溯创建旧回执；当前同日已有的登记经本人重新确认可保存同一个冻结计划的回执，不重抽、不重复申请。客户端不能提交奖励、身份、补签或过去周期，原有跨周期确认校验仍在。

/ecore life → 签到登记回执 或 /ecore native invoke life check-in-receipts 只读显示本人最近最多 14 条，跨日、重启后仍可查询，不对外按回执号索人。回执证明登记，不证明银两、经验、声望或物品到账；未结算照旧不计入签到连击与成就。补签资格仍是独立的只读查询，不登记、不扣费、不签发回执。未新增 Core 权限、结算钩子或奖励发放，Windows、BDS 和客户端验收待执行。

### 可核对的本地结算计划 007

Life 007 从原回执冻结的向量固定生成分项计划：银两（含抽到的额外盘缠）与声望只有一个共用的账本执行键，真实 BDS 经验单列，存在物品时才有物品项。原有可核验的待结算回执从真实计划逐项核对后补全分项；历史已结算、没有真实回执或来源不一致的不自动补录。新回执与分项在同一 SQLite 事务产生；各项执行键由协议版本、来源回执和分项固定派生，重启不变，不在查询中返回；执行键不是秘密，不能单独用来授权。分项和绑定的原回执不可改写。

/ecore native invoke life check-in-plan <本人回执> 只读显示这份确切冻结计划；不是本人或没有此回执时返回同样的未找到。两种药剂仍显示原计划含义及隔离领取条件，不作已交付凭证。007 不添加 Core 请求、资产权限、证据写接口、结算标记或发放；本地键不是授权或支付凭证。正式接入仍需独立的 Core 每日原子入账与原单查询、可信 BDS 存档逐项凭证，以及真实存档崩溃与重载验收。

### 隔离存档的账本单与原单对账 008

此入口默认关闭，只连接专用的 Core 验证账本，不使用通用资产调整。除独立启用 Life 外，Core 必须使用验证构建并私下配置 developmentValidation=true、validatedAssets=true 和 validationLifeCheckinWorld（隔离世界 32 位非零小写十六进制 ID）；正式 Core 不提供这个入口。Host 同时须有私有 config/life/checkin-ledger.json，严格包含 mode=isolated-test、storage_path（真实 BDS 存档绝对路径）、world_instance_id（与 Core 一致）。真实存档根目录须有匹配的普通文件 .eternalworld-life-ledger-id。不要在正式服、生产资料库或公开仓库部署这些设置。

/ecore life-ledger confirm <本人今日回执> 仅接受同一游戏线程上已完成初始化、当前完整认证的生存或冒险会话。Life 从该玩家、当前 04:00 日周期和之前冻结的分项读出金额。Host 先向 Core 查原始单；只有 Core 已核验同一隔离世界且确切无记录、当前日和存档仍吻合，才在 Life 固化此世界的绑定并请求专用事务。/ecore life-ledger recover <本人回执> 只读 Core 的原始提交，可核对跨日已绑定的申请，不重新入账；找到完全匹配原单后仅补写 Life 的本地关联。任何拒绝、冲突、不确定返回、世界或账户不符均不得当作空记录使用。

Life 只保留不可变的原 Core 单和入账时间。命令没有物品或经验发放、补签、里程碑、可用客户端资产参数，也不改签到结算或连签。相同回执可重查，但不能转移到另一世界或用别人的资格。原单已关联也只证明隔离账本腿，不能用作整笔到账的证明。Windows 构建、隔离 BDS 客户端、保存与故障重放验收未执行。

### 原版签到经验：隔离单次交接与独立复核（012）

只有已登记今日普通签到且原银两、声望账本经 Core 确认的真实生存/冒险玩家可以请求。原版 XP 为同一 v1 冻结计划的 60–120 点，不接受客户端金额，不给补签、其他玩家或历史日期发放。宿主须同时核对两个隔离开关：原有签到账本和私有 `config/life/checkin-xp.json`。后者同样只包含 `mode=isolated-test`、实际存档的绝对 `storage_path`、非零小写 32 位十六进制 `world_instance_id`，并使用该存档的独立普通文件 `.eternalworld-checkin-xp-id`；两套标记须为同一实际隔离存档。仓库不安装任何开关。

先完成 Core 的签到账本原单，再用 `/ecore life-xp confirm <本人今日签到回执>`。Life 事务先固定玩家、存档、服务日、原始两个回执、数量、交接身份和写前原版经验；Host 在同一游戏线程复核原经验和 UTC+8 04:00 周期，再调用固定版 [Player API](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/actor/player/Player.h) 增加精确 XP。仅将精确在线增量记为临时观测，不调用全服强制保存，也不推断 BDS 存盘。取消、微调、不同增量、游戏崩溃、切服或观测超时均留原单待人工调查，不创建第二次写入，跨周期更不会补做旧单。玩家可用 `life check-in-xp-status <本人回执>` 只读取得自己的尝试号。

服主通过 Core 本人角色授权使用 `life check-in-xp-audit <尝试号>` 查看本次待查信息。**只有观察完成且存在两份独立、实际留存、针对本尝试的证据才允许勾验**：

1. 隔离测试的专属操作链：记录相同存档、玩家、服务日、尝试号和写前状态；从写前到退出不得有其他得失经验、附魔、命令、死亡拾回或插件写入；记录同一会话、触发、在线结果与正常退出。归档该操作链的 SHA-256。
2. 从正常退出后的实际存档中取得**独立证据**，离线确认或在隔离克隆重启后重新加载同一玩家，核对世界和操作链关联、经验属性与预期结果，保存来源和重载记录并取另一份 SHA-256。单看截图、在线数值、两个总量刚好相同或随手提供两个摘要都不是有效证据。

完全满足才由 Owner 输入 `life check-in-xp-audit saved-reload <尝试号> <操作链SHA256> <独立重载证据SHA256>`。程序只核验证据声明、独立摘要不可跨单引入、原单绑定和角色，**不代为读取这些外部证据文件**。原厂存档证据仍需运营者实际取得。缺失在线观测、记录断链或不确定就不复核、不重试。审核仅原子记录 XP 腿及江湖已得经验累计，不结算整笔签到、不发背包物品、不改补签或里程碑。

备份必须协调 Core、Life 与隔离 BDS 存档。回到独立旧快照可能使某一库丢失作业原单，本功能不能证明独立恢复前的写入已不存在。发现跨库回滚或档案复用，先停用 XP 开关并人工核对两份证据，不能把缺单当作重发许可。Windows 构建、真实 BDS 的等级跨越、正常重载及崩溃/恢复验收仍需执行。

### 普通签到物资：独立隔离包裹（Life 013、Commerce 024）

本人当日日常签到的真实银两/声望原账已由 Core 核验后，验证版可用 `/ecore life-items confirm <本人今日签到私密回执>` 领取一项明确映射的冻单物资。仅分配原版栈，不接受玩家提供的物品数据：面包 3–6、熟牛肉 2–4、火把 8–16、箭 8–16、铁锭 1–3、纸 4–8、绿宝石 1–2，数量必须与原冻单逐件一致。仓库初版及当前 v1 生成代码与规格均为熟牛肉 2–4，原版物品为 [minecraft:cooked_beef](https://learn.microsoft.com/en-us/minecraft/creator/reference/source/vanillabehaviorpack_snippets/items/cooked_beef?view=minecraft-bedrock-stable)。此前文档所述 3–6 未获原生成代码支持；超出 2–4 的原记录不发放、不缩量、不改旧计划。两种各一瓶的原始药剂冻单仅映射到普通饮用版：`healing_potion` → `minecraft:potion` aux 21，`night_vision_potion` → 同一物品 ID aux 5；不接受 22 强效治疗、6 延长夜视、水瓶、喷溅、滞留或任何替代品。盘缠为附加银两的冻单没有物资腿，不能再领包。

药剂的变体取 [Microsoft Bedrock Creator 表](https://learn.microsoft.com/en-us/minecraft/creator/documents/create-custom-potions?view=minecraft-bedrock-stable)中的非增强、非延长值；该表的版本并非本项目锁版。锁定 [LeviLamina v26.60.14 原版堆栈 API](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/item/ItemStack.h) 与 [运行期药剂表](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/item/alchemy/Potion.h) 在预检和实际写入时再次核对：必须是原版 ID、准确 aux、单一基础效果、运行期 ID 表中唯一的非空名称和唯一的编号，且保存与重读一致；普通夜视还必须与延长变体可区分。任一条件不符拒绝发放，不更改冻结条目。Commerce 026 仅正向扩充物资码；新药剂包裹区分码 8/9，保留旧包裹的指令、ID、数量、审计摘要与 025 保存证据关联。待锁定 BDS 与真实客户端确认，不能把源码支持当成已发放。

仍需原签到账本隔离配置和单独的私有 `config/life/checkin-items.json`；后者只包含 `mode=isolated-test`、真实存档绝对 `storage_path`、非零 32 位小写十六进制 `world_instance_id`。真实存档根目录须有独立普通文件 `.eternalworld-checkin-items-id`，其值与同一实际存档的账本标记、Core 批准隔离 ID 一致。仅 Commerce 验证构建提供本服务；仓库不安装任何生效配置。

- Host 只读取经 Core 核验的原账，不再给银两；Life 对照今日 UTC+8 04:00 周期、同一真人会话的回执和 v1 物资腿。Commerce 以玩家、周期、世界及两条原回执保留唯一包裹，Life 确认同一个包裹号后才能进入背包。本页不接受客户端物品、数量、槽位或 NBT，不走通用寄售或系统市场领取口。
- 复用 P3 的空格预检、编码后栈摘要、持久尝试和 Owner 复核。只用空格，不堆叠、不掉落、不拆包、不补发；在线成功仍是待复查，必须独立核验实际背包存档。复查成功的同一原单只读返回，不发第二次。确认未送达后，方可在同一签到周期使用当次复核的准确尝试号显式重领：`/ecore life-items confirm <本人回执> <尝试号>`；未核验或跨周期均不可重领。若重置了某一数据库或复制了存档而不保有完整关联，先停用并人工核对，不能把缺失或不确定当作未送达。
- 这里只处理物资腿，不改 XP 证据、补签、连签和整单结算。Windows/BDS 及真实存档复核待验收。

### 普通签到闭环：原服务日与连签（Life 014）

已在同一隔离存档登记、交付并取齐真实凭证的玩家，可用 `/ecore life-finalize confirm <本人签到私密回执>` 核对原单。必须重新向 Core 正面验证本人冻单的银两和声望组合，Life 必须已有该次 XP 的独立实际存盘复核；有物资腿时还必须向 Commerce 只读取出同一个已绑定包裹的 Owner 保存复核原证明（精确物资数量、原包裹与尝试、槽位前后指纹和复核摘要）。在线背包、单方状态位、预检记录、找不到包裹、药剂暂未映射、旧原单缺乏可关联保存证据都不等于已发货，也不会被当作无物资；只有 v1 冻结计划明确选中额外盘缠且不存在物资腿才免核物资。

Life 单一事务固化核验过的 Core、XP 和可选物资三部分证据，然后只写原申请对应的 `settledAt`。相同原单重放只读取已完成记录；有修改、缺失、跨库错配或历史未留下完整凭证则不自动接管，也不补发或回滚奖励。此操作允许独立证据晚到，核验完成后记回原 UTC+8 04:00 服务日，状态页以相邻已结算日期连续计数；今天仍待核验时可查看截至昨天的连续天数。不会根据结算时间冒充当天签到，不按旧里程碑补发额外银两，不执行补签、退款或修复付款。协调恢复 Core、Life、Commerce 与 BDS 实际存档，不以丢失本地凭证作为重发授权。仍需 Windows 构建和真实隔离服验收。

### 悬赏经验：原单、一次性 Core 许可与存盘核验（016–017）

这是独立于签到的原版经验腿。仅接受同一已核验存档、同一真人、同一发布版本中实际完成并冻结的悬赏申请，且单独取得 Core 的同世界、同原单、同经验量一次性许可。混合单必须有独立复读过的实际 Core 银两/声望原单；纯经验单这两项须确切为零。`/ecore bounty-xp confirm <本人悬赏奖励私密回执>` 只选原单，不收数量、玩家或存档参数；冻结经验须为 1–1,000,000 点，超过上限不截断、不拆发。纯经验冻单不走资产账本，不生成零金额单，也不借签到发放。

服主需独立配置 `config/life/commission-xp.json`（isolated-test、真实存档绝对 storage_path、同一私有 world_instance_id）和实际存档根目录标记 `.eternalworld-commission-xp-id`；原悬赏观察及 Core 悬赏账本的隔离证明仍必须匹配。 此外必须存在同一存档的私有 `config/life/commission-xp-policy.json`，只含 `world_instance_id` 和至多 16 条 `awards`。每条精确声明 `definition_key`、`content_version`、`period`（1 日常、2 周常、3 活动）、`starts_at_unix_ms` 与 `xp`，同一任务版本/期不得重复，金额编辑本身不是 XP 授权。每次原生变更前再次核对该政策；撤销、过期或不匹配不变更存档。没有默认政策。Core 还需在私有 `validationCommissionXp` 中批准同一实际隔离世界及精确的任务、版本、周期、经验和有效时窗；该规则与 Host 的金额规则分别验证，仓库不提供默认值。Life 先持久化唯一尝试和精确写前经验；Core 009 才可签发唯一、最多 15 秒且不跨合同截止的一次性许可，Life 017 将许可号与时窗落盘后才可变更经验。若请求超时、许可已用、来源不符、Life 写入序列中断、恢复只有 Core 原单或效果存疑，均不能再次进引擎。观察也必须在许可时窗内；同量变化只视为在线证据，跨期可核验旧尝试、不重发。为防独立恢复后把 016 老周期当成从未领取，017 不允许为升级时已经开启的周期新建尝试；原实际尝试和独立核验仍可原样读取，不反推或重发。

Owner 可用 `life bounty-xp-audit <尝试号>` 核对并按独立操作轨迹及实际退出后重载存档的证据核验：`life bounty-xp-audit saved-reload <尝试号> <操作链SHA256> <独立重载证据SHA256>`。证据不得与任何普通签到或其他悬赏尝试复用。两份摘要是操作者实际核验证据的声明，不能代替实际文件或只看相同总量。已核实后只记本经验腿及累计已得到的原版经验；暂停、掉线、独立回滚或缺证据不重发、不标记整笔悬赏完成。物资和首领路径不由此操作变更。仍需 Windows/BDS 端到端验收。

### 原版经验累计：可核验经验球子集（Life 019）

显式隔离存档可累计真实玩家从已消费原版经验球实际进入等级/点数的正增量。不读可取消的经验事件名义金额；验证针对 [固定 LeviLamina 版本的经验球拾取实现接口](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/actor/item/ExperienceOrb.h) 与 [玩家经验属性实现](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/actor/player/Player.cpp)。Host 在服务器实际经验球的同步拾取调用中只接受一次匹配的引擎经验增加调用，取得并交叉核对写前写后总经验、同一稳定玩家/认证世代和同一存档；之后核验持久球实体已被消费。等级跨越按固定版的 XP 级别公式折算，无法可靠读取或取消、零/负变化、重入歧义统统不记。签到和悬赏的经验交接用自己的独立保存复核累计，明确排除此路径。

- `config/life/native-orb-xp.json` 为私有隔离开关，只含 `mode=isolated-test`、实际存档的绝对 `storage_path`、非零小写 32 位十六进制 `world_instance_id`。实际存档普通文件 `.eternalworld-native-orb-xp-id` 须与之匹配；无默认设置。
- 待确认和待写入的事实合计最多 256 条。正常按 30 秒或已核验真人真实登出批量落盘；同一事务以完整存档标识+持久经验球 ID 去重，再按玩家累计精确正增量。正常关停尽量提交；进程崩溃或容量不足可能漏记，不补造。重复或冲突的不累计第二次。
- 这不是把原版经验写入或存盘的替代能力。没有把附魔/铁砧消耗当成负累计，没有纳入非经验球直接经验、指令经验、仅修补物品未进入玩家经验的变化。该版本没有从已落地的球实体取得可靠的生成分类，因此只证明一次真实经验球拾取与正增量，不声称能区分死亡后拾回和天然来源。Windows/BDS、属性跨等级实测及真实拾取与停服边界待验收。

### 补签：精确历史原日的隔离预留（Life 022，无扣费）

可使用 `/ecore life-makeup reserve YYYY-MM-DD` 对本人原日明确预留，最多追溯此前 7 个 UTC+08:00 04:00 服务日。已有任何普通签到记录的日期不可用；每人每原日只能有一张私密原单。自然月按北京时间日历记录供复核，不形成月度次数上限。过去模糊的“第几天”不会在确认时换成另一日。使用 `/ecore native invoke life makeup-original YYYY-MM-DD` 可只读查看本人原单。

Host 只在明确配置 `config/life/makeup-reservation.json` 的隔离存档执行，严格包含 mode=isolated-test、实际存档绝对 storage_path、非零 32 位十六进制 world_instance_id；真实存档普通文件 `.eternalworld-makeup-reservation-id` 必须一致。Commerce 验证版在每次准备重新解析私有经济候选，核对当下直接回收下界、最新未撤销 Owner 批准的原编号、完整候选摘要、审核材料摘要和批准覆盖的*执行服务日*，不把计划中的漏签日当作批准窗口。更改候选、撤销、过了窗口或账本身份不符时不建立新预留。

此玩家预留入口只绑定 150 两、原漏签日期、请求时间、签池 v1 和最新批准来源。**不会扣费或抽奖，不会插入历史普通签到，也不重抽今日普通奖励或影响连签。** 同一原单精确重放只读；变更规则或批准不会改写旧原单。

### 补签：收费原账后的私密奖励原单（Life 025）

内部 Life 原单只接受当前已认证、隔离存档相符的 Host 从 Core 014 重新读到的确切 150 两真实扣费原账。本人、漏签日、存档、预留号、收费单号和实际账本交易号必须同原单一致；普通签到已存在、原账缺失或跨库不符时停止。只有显式内部冻结动作才建立记录，查询和重放不会扣费。

使用 Core 在扣费事务中自行产生的账本交易号，固定解析普通签到 v1 相同的基础银两、经验、声望和十个等概率盘缠分支；每个分支内数量仍均匀。结果只在扣费原账验证后才进入 Life 原始记录，同一收费收据不能为第二日或第二人开奖。相同原账在故障后只恢复同一结果；真有不可解析或证据异常则冻结待核，不换交易号、不重新抽取。该奖池原单不是发奖凭证，不改普通签到/入场证明，不记连签、不发里程碑银两，也不会直接发银两、经验、声望或物资。

仍需各奖励真实收据、连签归档、跨库不确定扣费的处置门槛及 Windows/BDS 验收；以上齐备前不要开放独立缴费或直接消费奖池结果。

### 补签经验：原单一回交接与独立存盘复核（Core 019 / Life 028）

内部宿主调用先核对真正的已付费原单与 Life 025 冻结快照，再读真人同一隔离存档的原版总经验。额外要求私有 `config/life/makeup-xp.json` 及该存档上的 `.eternalworld-makeup-xp-id`（格式与补签预留相同，两者存档 ID 必须一致，无默认配置）。Life 先持久保存唯一尝试。Core 独立读取并验证原始扣费账本，再按其随机交易号重算签池，最多准许一次 15 秒的原版引擎调用；Life 保存确切许可后，才使用固定 LeviLamina 的原版经验接口，对照写前/写后总点数。既有原单、过期、已发生但未获回执或独立存档回滚，不视为未发生，不重新发经验。

只读核对可以返回尝试状态。真实获得 Owner 角色的操作者可查 `life makeup-xp-audit <尝试号>`；只有外部实际核对了当次操作轨迹及玩家退出后独立重载存档的总经验，才执行 `life makeup-xp-audit saved-reload <尝试号> <操作链SHA256> <独立重载SHA256> <重载总经验>`。不同两份证据不能跨补签/普通签到/悬赏复用；在线相等不能代替存盘。命令不代读外部证据文件，写入的只是经独立复核的经验腿和一次经验累计，不是整笔补签结算。没有独立发放经验的玩家命令。

### 补签：隔离服本人确认收费并继续同一原单（Life 031）

- `/ecore life-makeup preflight YYYY-MM-DD` 只检查本人已预留的原日及 150 两费用，不抽奖、不扣费、不写申请。Core 实际查余额与同一份当前 Commerce 经济批准；Commerce 另核对 v1 全部九个物资分支、数量范围及同日是否已有原包裹。宿主用实际游戏注册表、原版总经验和背包空槽，试编解码所有候选的标准物资，包括治疗、夜视的原版效果变体。预留、物资和经验必须开启在同一个真实隔离存档，且账本、经验、物资和结单服务齐备。检查就绪不是写入或存盘承诺；空槽、会话、审批或服务日随后变化仍会拒绝。
- `/ecore life-makeup start YYYY-MM-DD confirm-150` 才是明确确认。最多此前 7 个北京时间 04:00 服务日。Life 031 先持久锁定一次同人同原日的确认，然后仅 Core 014 可扣固定 150 两。只有重新读到那笔真实原费，才允许冻结原奖池并推进同一原单的奖励；现有原账只返回，不再扣。已锁定但收费不明、仅剩 Life 奖池或 Commerce 原包裹、两库不符等均停下核查，允许人工调查，不自动退款或重扣。
- `/ecore life-makeup continue YYYY-MM-DD` 只能推进已有真实原费的原单，不会提交费用；旧的真实付款仍按其原批准、原回执和原奖池取证，不用新批准重开。银两和声望实际账本、原版经验、原物资各自核对，不重派已有或不明的尝试。独立保存证明齐全时再用 `close` 登记原日并计算连签，不为补签额外发里程碑银两。仓库不提供默认/生产配置，尚未执行 Windows、隔离 BDS、真实客户端或故障验收。

## 知己名录

游戏内从 /ecore life → 知己名录打开原生 Bedrock 表单；/ecore native invoke life friends 保留为命令入口。名录按本人活动记录显示知己、收帖、发帖与避世条目，每页最多八条，只展示关系或书帖编号。打开详情会重新校验该编号仍在本人对应栏目；所有写入由同一 Core Invocation 鉴权和 Life 当前状态裁决。

表单支持查看或生成本人知己码、换码、输入定长知己码后确认发帖、接受／谢绝／撤回书帖、解除知己、加入／解除避世及显式切换隐世偏好。取消或关闭确认页不提交；已关闭的书帖不能被旧表单重新接受。表单沿用 Life 的同一认证会话、Core 世代、两分钟时限及弱生命周期保护。不会显示他人的邀请码、账号、公开在线状态或按名搜索，不广播结交或上线通知。双方主动同意的上线提示仅发往匹配的游戏内会话，见下。

- `friends code` 查看或首次生成本人的随机知己码，自行分享给希望结交的人；`friends rotate` 令旧码失效，不影响已有书帖、好友或屏蔽关系。不会向其他人返回我的有效知己码。
- `friends request <知己码>` 登记一次待确认的结交书帖；本人重发不创建第二条待处理书帖。交叉申请不能跳过同意。收帖人从知己名录取得书帖号，使用 `friends accept <编号>` 或 `friends reject <编号>`；发帖人可 `friends withdraw <编号>`。命令编号不加 #。
- `friends unfriend <编号>` 双向即时割袍。`friends block <知己码或本人书帖/知己编号>` 写入单向避世名单，原子关闭双方当前关系或待处理书帖，并阻止双方再递帖；`friends unblock <避世条目编号>` 不恢复旧关系。拒绝或撤回不等于屏蔽。当前名单限制 Life 内书帖、私密上线提醒与 World 同行原生决策，尚不拦截伴礼。`friends hide on|off` 保存本人隐世偏好；隐世期间暂停收发私密上线提醒。
- 发帖时根据本人 Core 声望资格预留发送者名额，并在接纳其他关系时计入仍在等待的发帖；收帖同意时核验收帖人自己的剩余名额。从始至终不查询另一方声望，不扣除声望。门槛按 30 人 / 1500 声望 50 人 / 5000 声望 80 人；正式读门关闭时不假定扩容，保守使用 30。预留基于双方各自发起动作时的权威资格以及规格规定的声望不会扣除；若未来支持管理降级，需增加资格失效处理。
- SQLite 002 在 001 基础上原子新增关系、屏蔽、隐世、邀请码与幂等记录，不修改旧引导或签到数据。待确认书帖及正式关系约束同一对玩家只允许一条，只有双方明确同意后才成为知己。稳定的 Core 请求 ID 隔离至本人，重放旧动作不会因状态改变而重新递帖、重新结友或重新屏蔽。按需要另设每小时 24 次发起、单收件箱 80 条和本人屏蔽 128 条的技术保护，不发奖励、不写其他模块数据库。


### 新手银两：隔离存档实际账本

`/ecore starter-silver confirm` 由当前已完整认证的生存/冒险会话操作。先通过 `/ecore life` 阅读并确认引导、登记本人行囊申请。命令不接收玩家、回执、金额、世界或生效时间等参数，Host 通过 Core 本人查询获得私密回执，Life 重新核对首登记录、引导、版本 v1 和冻结计划。物品和银两使用同一份不可更改的世界绑定，分别启用和核验。

只有明确开启的隔离 Core 验证构建可以入账：私有 `core.json` 同时指定 `developmentValidation=true`、`validatedAssets=true` 和 `validationLifeStarterWorld`。Host 私有 `config/life/starter-silver.json` 严格包含 `mode=isolated-test`、`storage_path`（当前实际 BDS 存档的绝对路径）、`world_instance_id`（与 Core 一致的非零 32 位小写十六进制）；该存档根目录以普通文件 `.eternalworld-starter-silver-id` 提供同一 ID。与普通物品在同一隔离存档联调时，两套开关应分别配置且使用同一 ID。仓库不提供生产或默认生效配置。

Core 005 一次事务新增 **300 两（30,000 最小单位）**、唯一银两分录及专用原单。唯一键按真实玩家入账一次，而非按世界、会话、重试或重建后的申请回执分别发钱。仅首次确认且 Core 确切无原单、Life 已持久化绑定时尝试写入。Host 重新核对存档，Life 010 仅关联 Core 返回的准确提交原单。`/ecore starter-silver recover` 只查原单并补关联，不重新发钱。遇到 Core 缺单但 Life 已关联、后置写入不确定、世界不匹配、跨库回滚等情况不得推断成功或重新补发；应先停用并核对隔离数据。

这只是行囊银两部分；不发行普通物品、受保护手册、声望、经验，也不将整包标记为完成。验收需另外覆盖真实 BDS 身份、跨世界拒绝、重复确认、重启补关联和账本尾检查。

### 双向授权的私密上线提醒

默认不收发；既有知己关系和默认的非隐世状态都不算同意。本人可在知己隐私表单明确开启或关闭，也可使用 friends presence on|off。Life 004 迁移保留原书帖与已处理请求，未迁入任何同意记录。双方都同意且仍为确认知己，并且都不隐世、任何方向均未屏蔽，Life 才给出已知关系编号。隐世不会删除已保存的同意，退出隐世会恢复原选择。仅单独发给对方正在使用的游戏内连接，不显示昵称、账号、维度或位置，不广播，不发离线消息，不提供在线列表。

固定 LeviLamina 26.60.14 的 PlayerJoinEvent 发生在原生本地玩家初始化处理之前且可取消，Host 不在这里发消息。只在真实连接原先未初始化、Core 接受后记录短时值候选。后续真实 Level tick 须找到同一 Core 实例、同一真人 PlayerId 和连接世代，且引擎已完成初始化、不再加载；收件人也必须是同一实际服务器 Level 的当前已认证会话。发送前通过只有 Host 可查的 life.native.friend-presence.v1 权威逐对复核双方同意、关系、隐世和屏蔽状态，并重新核对收件会话。启动重绑、重复初始化、已断开、无资格或八秒未确认均丢弃。五分钟内同一知己的重复上线限流，同一接收方提示至少间隔五秒，超限不补发。未运行 BDS 及真实客户端验收。

### 同行邀约的避世联动

Life 只向声明 Life 依赖的 World 提供当前双向许可结果，仍独占知己与避世数据。不导出名单、屏蔽方向、玩家是否存在或在线状态，不允许以此接口自行发消息或修改关系。World 的创建、接受和准备完成分别重查，任一方屏蔽即拒绝，不缓存结果；Life 不可用也拒绝。此处未增加实际传送、扣款、UI 或其他副作用。

## 悬赏奖励原单（015，隔离存档）

已通过 Core 认证的玩家，先从本人悬赏进度确认条目标识和首次符合条件的锁定版本，再输入
`/ecore commission-reward confirm <悬赏ID> <本人锁定版本>`。Life 仅为同一已核实存档中**落盘记录达到目标**的本人建立唯一原单；同条目、同周期只保留一份。当前定义必须仍公开并处于有效窗口，且与首次锁定的历史发布版本具有相同任务和三项条款。只改文字且规则、条款均相同的新版不影响原进度。没有条款、已撤回或超期均不能新发起，不将计划当资格。

须同时通过悬赏观察器的原隔离存档验证、独立私有 `config/life/commission-rewards.json` 和同存档标记 `.eternalworld-commission-rewards-id` 验证；文件形状与观察器相同，仅含 `mode=isolated-test`、实际存档绝对路径和同一 `world_instance_id`。Core 另要求独立精确的服务器私有政策，匹配用途、存档、条目、原版本、周期和银两/声望数值。没有默认开关、规则或预置金额。真实当前账号和会话由 Core 再核验。

Host 先查原账，只在 Core 明确确认没有原单且存在有效批准时，才请求一次联合银两/声望入账。已有原单只核对和关联，不再发钱；不确定、超时或政策变化不自动重试。Core 还按本人、悬赏标识和周期去重，重置 Life 数据或只换文案版本不能重复发放。已经有私密原单时，`/ecore commission-reward recover <原单>` 只重读并关联确切 Core 回执；周期结束后也不会凭新确认补发过去的奖励。未确认结果请先核对原单。经验与这笔账分开：本路由不发经验、不算整笔已结算；只有经验的版本只登记待处理原单，不造零金额回执。未运行构建或真实服务器验收。

### 悬赏原单整单结算（018）

在同一隔离悬赏存档，使用 `/ecore commission-reward finalize <本人私密原单>`。这一步只核验并登记结算，不发钱、不添加声望、不加经验。它按原单三项金额决定证据，不把缺项当成已到账：

- **只有银两／声望**：必须重读并核对确切 Core 原账；没有经验项就不需要经验证明。
- **只有经验**：不查、不创建零金额 Core 钱包原账。必须有一次性经验执行许可，确切原尝试以及独立的真实保存和重载复核。
- **两类都有**：两个分项都必须核验到同一玩家、世界、原单、锁定版本和完整数量；正常入账、经验仅在内存可见、复核缺失或证据冲突时都不会把整单标记完成。升级前仅保留有真实原账及已保存独立复核的旧混合经验尝试，不因此重复发放。

允许在任务结束后核验已经实际完成的分项，但不能借结算补发或重试缺失的原资产。同一个原单再次运行只核对并返回原结算回执。记录只覆盖数据中确切公布的银两、声望和经验，不表示附加物品、全勤奖励或 Boss 战利品已经发放。未运行构建、真实存档测试或客户端验收。

## 悬赏进度 003：仅隔离存档的敌对击败

默认不订阅引擎事件，须显式启用 Life 与 Content、完成原有 Core 独立授权，并在 Host 私有运行配置 config/life/commission-observer.json 填写严格对象：mode 为 isolated-test，storage_path 为被授权测试存档的绝对路径，world_instance_id 为此存档稳定、不为零、32 位小写十六进制标识。该存档根目录还必须有常规文件 .eternalworld-commission-id，内容完全匹配标识。不同测试存档应使用不同标识，不要把私有配置或实际存档提交到 GitHub。无文件、配置错误、身份不匹配或缺服务均不启用监听；成功只记一条无路径无标识的日志。

Hook 使用固定工具链 LeviLamina 26.60.14 的 MobDieEvent。只收集敌对非玩家 Mob、双方处于同一真实维度、仇恨目标等于直接近战最后一击的已认证生存/冒险玩家；环境、创造模式、间接攻击、替身及非当前存档一律不算。该事件在原生死亡调用之前触发，因此先按持久 ActorUniqueID 暂存候选，再在该测试世界的后续服务端 tick 解析同一实体；只有尚可找到、已不存活且生命值归零才递交给 Life。失联、不能确认、跨刷新边界或检测负载都按未确认处理，不补造行为。尚未识别刷怪笼/蛋来源，不能宣称生产环境反刷已完备。

Life 从 Content 取当前真实发布、且在观察时生效的悬赏元数据，不能由 Host 或玩家提交任务目标。稳定标识为完整 128 位存档标识 + 64 位持久 ActorUniqueID，不使用连接内 runtime ID 或随机请求号。事务在 commission_facts 去重并更新相应 commission_runs，将玩家和存档、不同职类、周期与首次接受的版本绑定，只累加到目标。事件队列最多 256 条，常态每 60 秒、登出、停用和达到队列上限时集中落盘；进程崩溃或候选未确认可能丢失尚未写入的事实，不当成恰好一次持久交付。观察行为本身不触发任何资产发放。采集、采矿、探索与生产积分尚未接线。Windows 构建、真实 BDS 及客户端验收待执行。

### 已成熟的小麦（020，独立隔离开关）

只有服主显式在已核实的同一悬赏观察器存档根放置普通文件 `.eternalworld-commission-wheat-id`，并写入与原 `.eternalworld-commission-id` 一致的存档标识，才启用此来源。仓库不写配置、不预发任务；Content 须实际刊行当前有效的 `mature-crop-harvested` 定义。

Host 观察固定 [LeviLamina SurvivalMode::destroyBlock](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/gamemode/SurvivalMode.h) 的真实结果，不改原操作与保护判定。只在同一隔离主世界、认证的生存类玩家可见近距离、区块已经加载、原版 `minecraft:wheat` 的实际 `growth` 状态为 7 时记录候选；取消、拒绝、非近距破坏、未成熟块、原坐标没有实际变为空气都不计数。数值状态根据 [Bedrock 方块状态](https://learn.microsoft.com/en-us/minecraft/creator/reference/content/blockreference/examples/blockstateandtraitlistings?view=minecraft-bedrock-stable) 读取，不使用背包、掉落、玩家命令、计时或原版 ID 的默认方块状态。

一个坐标在同一世界、定义和周期内最多计一次，即使重新种植、重复观察或回放同一地块也不会重复入账；实现只覆盖成熟小麦，不把其他作物混入。与版本锁定和封顶的真实进度同事务写入，首发时从其本人已落盘的该类坐标证据验证是否达到目标。按原观察器上限批量落盘；尚未提交的事实可能在进程中止时丢失，不自动补记。不直接发奖；领取仍走发布条款、隔离授权与原回执链。未运行构建、BDS 或真实存档复核。

### 普通签到物资：独立存档终局证明

Commerce 025 在服主独立核实实际存档并确认原交割送达时，与原交割最终状态、原保存证据引用及原槽位计划原子封存摘要。宿主只读接口必须匹配同一玩家、世界、签到日、Life 原单、Core 原入账回执、物资代码和数量、原取件单及最终尝试；验证原槽空指纹、预期物品指纹及服主保存核验关联。不对未复核、未知、旧记录缺少封存、或证据不符的交割返回完成证明；宿主查询不触碰背包、不创建新取件单。真实隔离服存档验证仍必需。

### 补签：原日固定费用与独立到账证明（Core 014，内部接口）

Core 014 用认证玩家与漏签服务日锁定唯一固定费用，150 两即 15000 钱。只有验证版、有明确绑定的隔离存档、Life 022 私密原单、真实当前本人会话，以及当天重新匹配的 Commerce 原始批准才能触发内部扣单。私有 Core 配置 `validationMakeupFee` 只接受 `world`（32 位小写十六进制）、`scopeDigest` 和 `systemSnapshot`（均为实际核验的 64 位小写十六进制），不提供示例批准。已有普通签到、审批失效/错配、经济证据不匹配、服务日越界或余额不足，均拒绝新增扣单。

该私有事务写主账、同一账户唯一负 15000 钱的明细和不可修改的原单关联；重查核验原交易、余额变动、回执与冻结词条，不重复扣。原回执可在仍配置该隔离世界时跨日核验，不要求旧批准仍处于执行窗口；读不到或证据冲突不当作成功。只实现内部 Host 能力，**没有可单独扣费的玩家命令**。Core 014 本身只核收费；后续奖励和连签另见下文，不能把扣费认作已补签。真实经济快照包含外部规则时需要运营者独立核对，程序不代替这份经济审计。

### 补签：原银两和声望到账（Core 018，内部接口）

仅凭真实 Core 014 扣费原账、Life 022 原日和 Life 025 原冻结计划。在同一已认证的隔离世界内，Core 自己复核原交易与唯一扣费明细，再从原收据重算 v1 奖池。客户端或其他奖励入口不可提供币值、任意收款账号或另一天。审批过期不抹掉已付旧原单，但不能凭此产生新的扣费资格。冻结后丢失本地投影重建仍使用同一原收据，不能重抽。

银两腿是原基础银两加上且仅加上盘缠分支的银两，声望固定使用原签到规则。一笔 SQLite 事务写两条实际分录、余额及独立补签回执；精确重查验证两条分录并返回原账，不复发。此接口不接玩家命令，不能发经验、物资、修补连签或补发里程碑银两，不代表完成补签。

### 补签经济审计（仅验证，Commerce 028，不开放扣费）

- v3.3.3 §23 固定 150 两、往前 1–7 个北京 04:00 服务日，普通签到原奖池不改。原 v1 基础银两期望为 120 两，10 等概率分支中纯盘缠分支额外贡献 7.5 两；必须将九个物资分支可通过系统收购或合成等路径变现的价值也计入，而非将玩家叫价误当保证。若每个物资分支最大叠数的系统变现上界总和严格小于 225 两，整个原奖池的变现期望上界才严格低于 150 两。这只在独立审计的上界和实际配置继续成立时成立，不声称每一抽都亏损或已存在有效评估。
- 私有 Commerce 数据目录可由服主提供普通文件 `makeup-economy-v1.txt`（模块加载时读取，无内置样例）。首行六字段为 `v1 世界ID 开始服务日 结束服务日不含 系统经济快照SHA256 独立评估SHA256`，随后恰好九行 `原奖池物品ID 最大整叠可变现上界最小货币单位`，含两种原奖池药剂标记；不必填写现金分支。上界为各路径最大可实现净值向上取整，须包含跨天凑批、合成、回购与其他系统提现渠道。未查到已批准规则或私有配置变化时，审计不具备授权付款效力。
- 服主用 `market makeup-audit` 读候选，再用 `market makeup-approve <世界ID> <候选SHA256> <独立证据编号> confirm` 明确封存；`market makeup-revoke <世界ID> <候选SHA256> <证据编号> confirm` 只追加撤回，不修改历史。同世界最新决定生效，仍未开放补签扣费或发奖。后续须核对真实在用经济快照、按固定原日先锁定确认，且不在扣费前展示抽签结果、不因中奖不满意退款／重抽、补签里程碑不加发银两；连签仍需银两／经验／必要物资和原独立存档证据全部闭环。


### 山河远行：隔离的原生主世界徒步（Life 023）

仅在已经通过 commission-observer.json、物理存档路径及原 .eternalworld-commission-id 核对的隔离存档中可选启用。另需同一存档根目录的常规文件 .eternalworld-commission-walking-id，内容与原世界 ID 完全相同；默认不创建、不启用，不更改 server.properties。运行时要求该玩家的原生严格移动及回放设置实际启用。隔离开关不替代日后 Windows/BDS 验收。

26.60 在玩家原生 `normalTick` 入口读取[移动组件](../host/EternalHost/native/NativeMovementSample.hpp)，检查实体归属、移动前位置和当前状态向量是否绑定本人。缺少组件或无法验证时中断累计。仍需实服核对组件的更新顺序、重放和同一 tick 多次移动。只累计真人认证会话在已加载主世界地面上有输入的连续水平位移；加入、断线、位移起点不连续、非正常位置模式、传送/换维间断都会断开采样。无输入、载具、游泳/水/熔岩、飞行/鞘翅、爬行/攀爬、腾空、可观察受击时间及异常大步长均不计。正常地面疾跑不按状态强制排除；每服务器 tick 至多认可一段、水平每段最多半格，无法证明的回放或异常速度不补计。这些是证据阈值，不是服务器移动规则或完整反作弊。固定来源：[Levi 26.60.14 玩家更新入口](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/actor/player/Player.h)、[严格移动属性](https://learn.microsoft.com/en-us/minecraft/creator/documents/bedrockserver/server-properties)。

Host 短批次只提交千分格整数；Life 按已经公开且仍生效的定义/周期暂存，通常约 60 秒、达到目标或真实断线时保存，精确批次不可修改，重复/交叠时间不累计，同角色同原周期封顶。对不确定的发布和过期边界保守丢弃。未落盘的缓存可能在硬退出时丢失。既有奖励准备要求该玩家同周期原生凭证和已持久化进度都达到真实发布目标，不提供自动发奖、示例活动、贡献信誉或委托金额；后续钱包、XP、结单维持现有独立核验。没有同时实现生涯行程或「远行客」头衔。本次未运行构建、真实客户端/BDS 或存档复核。


### 矿山寻铁：原生生成与同一原块验证（Life 026）

天然铁矿证据与「玩家成功破坏铁矿」分开。仅限隔离 commission-observer 存档额外放有普通文件 .eternalworld-commission-natural-iron-id，内容等于已有的世界 ID。隔离验证服禁止插件/管理员绕开原生块写入接口直接改储存；不开生产，不接受人工坐标、旧矿清单、种子推测、背包库存、方块 ID 单独作为原生来源。

只接受固定 LeviLamina 26.60.14 的 OreFeature 原生调用成功、**同一调用内**处于生成或装饰后处理阶段的真实 LevelChunk 位置由 stone/deepslate 写为确切 iron_ore/deepslate_iron_ore、随即读回确为原矿的完整链。生成回调只返回锚点而非矿块列表，因此不能单独当证据。已知逐块改写、批量替换及卸载会撤销位置证明；重启后不复用在内存的生成证明。实际破坏还须核对当前真人原会话、主世界已加载区块、服务端视线命中原块、原生破坏成功、同一块写为空气且复读成立。已加载区块上的指令放置特征、普通放置矿、未亲见的旧矿、穿墙、替换、无法串联的延迟写入及非当前进程内生成均不计；不会把方块数当做掉落数量。

Life 按独立世界和原坐标永久防重，保留矿石类型、真人、时间和已发布委托原周期的不可变关联；只在按各自真实原始证据达标后准备既有领奖单。没有默认奖项、实物、银两或 XP 发放。SDK 只证实生成/写入函数声明，并不证实 BDS 实际会走这组同步符号。如果固定 BDS 路径实际在生成函数返回后才提交，当前必须拒绝，不准由坐标或阶段定义冒充天然矿。最终 Windows/BDS 要验收新生成铁矿、深层铁矿和旧矿/玩家放置/改写/重启等反例；实际运行结果见[验收记录](../TEST_REPORT.md)。新版用 `setBlock` 和 `setBlockSimple` 观察逐块写入，在 `setBlockVolume` 前后和原区块析构时清除证据。26.60 已移除旧数字方块 ID 的批量接口。参见[OreFeature](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/levelgen/feature/OreFeature.h)、[LevelChunk 写入接口](https://github.com/LiteLDev/LeviLamina/blob/9a5a19c926acf78118e0bb93c5e02276d64f114b/src/common/common/mc/world/level/chunk/LevelChunk.h)。

### 历史补签的物资原单（Life 029 / Commerce 031，隔离源码）

- 只接受同一个已认证游戏会话重新读取的 Core 014 原固定补签扣费，以及 Life 025 原冻结抽签。Commerce 独立从原 Core 收据重解不可变 v1 结果：现金分支返回可证明的空物资结果，错误、缺失或异地的请求不会被当作空。允许的物品仅有原有七种普通物资及标准治疗、夜视药剂，保持确切规格和数量。
- 原物资有货时，Commerce 创建按本人和历史服务日唯一的原包裹，Life 在任何引擎动作前锁定此包裹编号。真实空槽预检成功后 Life 只签发一次同记录入包许可。Commerce 写入同一选定槽格的前后证据，才允许这一笔引擎写入。
- 游戏内存状态不是收货。独立核验的原 BDS 存档必须由 Owner 记录 `delivered`，再以确定的包裹、同一尝试与审阅证据复核。发生中断、找不到另一库的原编号或确证本次未投递，均不重新发放；已有独立未投递记录只解除对此人其他库存交割的冻结，不修改本原单。
- 隔离 Host 要求 `config/life/makeup-material.json` 和存档标志 `.eternalworld-makeup-material-id` 同时指向原补签批准和扣费所用的同一实际存档。本批没有玩家命令，也不自行扣款、发银两、发经验或登记补签完成；只供整体收尾后的内部调用。没有执行 BDS、构建或测试。

### 历史补签的原日结算（Life 030）

- `/ecore life-makeup reserve YYYY-MM-DD` 只预留此前七个服务日之一的本人漏签原日，不收费。`status YYYY-MM-DD` 按当前真人会话逐项查原单，不抽取或重发。`close YYYY-MM-DD` 只在所有证据齐备后封存完成状态，不会替玩家发起付款或补发。
- 结算要求同一原日、玩家、存档及预留记录的真实 Core 扣费回执与不可变奖励快照；钱包腿必须已经落入原银两／声望，经验腿必须有独立重载复核；物资腿必须有同一原槽的独立存盘证明，或由 Commerce 正式核验当初确为盘缠分支的空证明。没有包裹编号本身不能证明无物资。
- 历史完成记录与普通签到表分开。同一原日不会重复记入；连签和永久签到荣誉读取两种已完成记录，跨到新的服务日也不会把旧凭证当成今天签到。此次结算不发放里程碑银两或其他里程碑奖励。
- 模块不从玩家命令、表单或任意文件参数接收钱包、XP 或物资结果。Host 按当前真实认证会话从原数据服务重查；权限变化、存档不符、任一腿结果尚不明确时保留待核。`status` 与 `close` 都不会调用任何发放或再次扣费入口。玩家启动付费仍取决于独立的扣费前全链预检，不能用本命令替代。尚未运行构建、测试或 BDS。

### 连续签到里程碑：只固化资格（Life 032）

仅在本人普通签到或历史补签原单**首次完整终结**的同一事务内计算；两者都须已有独立银两/声望、原生 XP 和原计划所需物资证明。原日仍是北京时间 04:00 划分的服务日，按同一存档的已证实原日判断是否连续，不因跨月清零。资格月份取实际完成证明时的北京时间日历月（00:00 换月），不是服务日起点、操作回放或将来领取日。若此次新增原日两侧的连续段都在某档下、拼接后首次跨过该档，才可能记录资格；移除缺口可跨多个真实新档。已经跨过的旧档不会因延长旧连签或再次终结而生成。每人每个自然月每档只有一份，换存档、旧原单重放及调整个人时区都不能重复取得。升级不回填旧资格；同月历史已跨档、旧记录缺确切证明造成连签边界不明、同月旧证明同毫秒而无法排序等情况不推定新资格。

冻结资格条款如下；这不是实际到账或可立即领取的承诺：

| 真正新跨过的连续天数 | 普通原单触发 | 所有触发来源的非银两条款 |
| --- | --- | --- |
| 3 | 100 两 | 100 XP、基础补给包 |
| 7 | 300 两 | 250 XP、20 声望、较好物资包 |
| 15 | 600 两 | 500 XP、50 声望 |
| 30 | 1,200 两 | 1,000 XP、100 声望、《江湖月帖》 |

**由补签终结触发时，里程碑银两固定为 0**，不影响已独立核验的历史签到基础奖。原始触发单及参加该连签段的每一天真实闭环原单都不可修改；本人档案仅展示本月已记录、未发放的档位。没有新领取入口，也不会写钱包、XP、声望或背包。后续须独立验证资产规则、补给包和月帖的私有原始物品定义，以及一次性发放/存档证明；不得自动从名称推定物品。本次未运行构建或 BDS。


### 15 日里程碑的隔离钱庄腿（Core 023，未开放领取）

仅限 Life 032 中本人确切的 15 日档原资格，且所有已封存原签到证据仍能核验；不能用当前连签数字、历史未结算记录、其他档位或另一世界替代。Host 私有桥要求真实隔离物理存档、当前 Core 认证会话、自身的 config/life/streak15-wallet.json（沿用 isolated-test、storage_path、world_instance_id 三字段形状）及同世界标志 .eternalworld-streak15-wallet-id。Core 仅限验证构建和独立私有 streak15-wallet-validation.json（world、month、maxAwards 三字段，限制一个确切世界和自然月，最多批准 64 份），不给普通模块发布此能力。默认不创建这些授权、不调用发放。

新款只允许在资格所在的北京时间自然月内提交：普通原单固定 +600 两、+50 声望；补签触发固定 +50 声望、不写银两分录。Core 同一事务写入实际账户、不可变原单、回执及独立账目；每角色每自然月 15 日档只能一笔，即使换存档或重复动作也不能变成第二笔。精确重查只回原收据；孤立事务、金额改动、错世界、错原日与发放不明时拒绝重做，不采用旧部分记录。资格里的 500 XP 只是尚未结算的原条款，回执不表示 XP 已增加或整个奖项已结算。

本批没有玩家命令、表单入口、自动领奖或 XP 写入。后续只有做成同一原单的一次性原版 XP 许可、真实保存/重载复核及整体终结，才可开放 15 日领取；3、7、30 日档的私有实物规则另待确认。未运行构建、测试或 BDS。


### 15 日里程碑原版经验内部腿（Core 026、Life 034，仍未开放领奖）

Host 先用同一实际存档和当前认证会话重新读取 Life 032 的已证明原资格及 Core 023 的**真实原钱包回执**；普通触发已有 600 两和 50 声望的原分录，补签只有 50 声望分录，经验步骤从不补银两或创建 Wallet。独立验证配置要求原钱包全部隔离开关仍然同世界，另有 Host 的 config/life/streak15-xp.json、物理标记 .eternalworld-streak15-xp-id 及 Core 的 streak15-xp-validation.id（同一世界 ID）。默认均不创建，生产 Core 不提供本权限。没有从玩家命令或表单调用经验写入桥。

Life 先封存同一资格、钱包、会话代次和原版写前总经验。Core 再复查真实原分录/回执，只在资格所属北京时间自然月签一份 15 秒租约，不允许跨月。Life 保留第一次许可，只有当前真实玩家、同世界且还在时限内才实际尝试一次原生 +500 XP。刷新、重连、暂停、崩溃、过期或写后结果不清楚均不能恢复为可再次执行；在线确切读回也只是待存盘，不是发放完成。

Owner 可用既有私密审核路由 /ecore native invoke life check-in-xp-audit streak15 <尝试号> 查询原单。只有实际核对专属操作链与退出后独立重载时，才使用该路由的 streak15 saved-reload <尝试号> <操作SHA256> <重载SHA256> <重载后真实总经验>。同一 Life 数据库内，操作链和重载摘要不能跨普通签到、补签、悬赏和此里程碑中的其他原单复用。原值不符、摘要不独立、缺真实在线结果或原凭证有变时拒绝。程序保留审核和准确读数，不自行读取或生成证明；只有真实审核后才增加江湖累计已得经验。仅内部钱包/经验两条证据路径，本批没有玩家领取或整体结单入口，不处理 3/7/30 日的物资。本次未运行 Windows 构建、BDS 或真实重载验收。

### 连签 3／7／30 日物资：现行私有政策核验（无发放）

v3.3.3 §22 给出「基础补给包」「较好物资包」「《江湖月帖》」名称，没有配置可发明的内容。Life 只读本月同一人、同一实际隔离存档、同一指定档位的原始资格，复核所有原签到／补签到期结案。Commerce 的隔离服务再独立对照当月的私有候选和独立评估摘要。三个档位分开批准，移除文件、世界／月份／原资格不符、版本替换或摘要变化均不放行。没有默认物资、占位礼品、银两替代或配套付款；未改变 15 日链路。

运营者的私有固定文件位于 Commerce 模块配置目录（不是世界里玩家可编辑的数据）：

- `streak-material-<档位>-v1.txt` 的首行是 `v1 <存档ID> <YYYYMM> <档位> <修订号> <独立评估SHA256>`。3 和 7 日只允许 1–4 条 `stack <已列入白名单的原版物品ID> <数量>`，按物品 ID 递增，不能重复，数量 1–64；白名单复用普通签到已经支持的七种基础物品。以明确审核的配置为准，不推测「较好」的包内价值。
- 30 日候选的正文必须为 `collectible minecraft:written_book`、`title 《江湖月帖》`、`author <实际署名>` 和 1–8 行 `page <运营者明确提供的正文>`。不接受普通物资代替月帖，也不自动补作者、正文、页或 NBT。此处只是对确切收藏品政策形状的审核，不是已能在 BDS 生成此书的证明。
- 已认证 Owner 可用 `/ecore native invoke commerce market streak-material-audit <3|7|30>` 查合法候选摘要。人工独立核查后，私有 `streak-material-<档位>-approval-v1.txt` 的唯一一行写入 `approve-v1 <存档ID> <YYYYMM> <档位> <修订号> <候选SHA256> <评估SHA256> <确认Unix毫秒>`。两文件独立且须同月精确匹配，删除批准文件即时关闭；这是私有运营审批，不宣称有密码学签名。没有内置样例商品或授权文件。
- 内部 Host 核验还需 `config/life/streak-materials.json` 与 `.eternalworld-streak-materials-id` 共同将入口绑定到实际隔离存档，并前后确认真实同一会话。返回仅为绑定原玩家、档位、月份、结案来源和当前审批的只读证据，不是冻结交付单。发放仍需对应的可信钱包／经验规则，不能将政策审核当成领取许可。

只做源码检查，未运行构建、测试或更改任何实际存档。

### 15 日原单的隔离预检、本人确认和终结（Life 035）

只对已经由 Life 032 按真实签到原证据形成的 **15 日无实物档**开放。本入口还要求单独的 Host config/life/streak15-player.json 与同一实际隔离存档的 .eternalworld-streak15-player-id，字段沿用 isolated-test、storage_path、world_instance_id；钱包和 XP 各自现有隔离策略及原生接口必须同时存在。所有文件默认不创建。Core 验证已获批自然月、剩余人数额度、实际钱包和声望余额仍可安全入账、独立 XP 批准及能容纳完整短租约的剩余时间；Host 还确认真人当前连接、实际存档和原版写前经验在可核验上限内。私有 Core 批准文件有修改，重启验证前不开始新发放。预检没有余额、经验或领奖资格变动，也不承诺之后必定到账。

- /ecore streak15 status YYYY-MM 只核对本人该自然月的原单。
- /ecore streak15 preflight YYYY-MM 显示确切原奖条款并生成仅此真实会话、同原资格和同写前原版经验的 60 秒确认码。普通原资格为 600 两、50 声望、500 XP；补签触发为 **0 两**、50 声望、500 XP。
- /ecore streak15 start YYYY-MM <确认码> confirm-15 消费一次预检码并复查全部正式条件。操作前永久固化原确认；只允许这个新确认调用已确切作用域化的 Core 钱包和原版 XP 一次性许可。迟到、余额无法继续入账、写前经验变化、关闭批准、换会话、旧确认均不触发发放；原单结果不明时只查原证据，不自动恢复或补发第二笔。钱包与原生 XP 跨存储，不承诺原子同时到账。
- 经验必须经 Owner 根据该次真实专属操作与实际退出重载审核。/ecore streak15 close YYYY-MM confirm 重新读取本人原 Core 钱包回执及同一原 XP 已存盘证据；只有两腿都确证才追加不可变终结回执。相同原单只重读原收据。本操作不发钱包、不写经验，不涉及其他档位或物资方案。没有验证的 BDS 结果不得标成完成。

仍需用最终候选运行 Windows/BDS 及独立实际重载后验收。不得在现有真实玩家存档上以预检结果当作一次发奖许可。

### 3／7／30 日的专用钱包原件（Core 029）

该钱包仅为后续隔离结单准备，不向玩家、业务模块或控制台开放。3／7 日新增可信 Host 内部传输，没有现成调用入口；30 日仍不开放。Core 验证构建及隔离资产开关、真实认证连接和相同 Core 会话世代缺一不可。Core 另要求私有 `streak-package-wallet-validation.json` 明确批准 `world`、`player`（不含 `player_` 前缀）、`month`、`maxAwards` 及 `tiers`（只允许递增排列的 3 和／或 7），没有默认配置；预检和新记账前会再次读取并按原样比对批准文件。内部预检读取同一钱包快照，检查本月活动范围、银两和声望整数容量、余额版本及剩余名额。已有原单只读原回执；未入账的可行性响应没有原单号、回执号或提交时间，不预留名额、不写入资产，也不是到账承诺。必须先通过当前真实会话读取并锁定 Life 032 原资格，对应同一玩家、存档、上海自然月、档位、触发日和普通签到／历史补签来源；物资和经验仍分别提交真实保存证据。没有这种全链路证据，不接出入口，也不宣称已结算。

Core 内部不接受调用方自填金额。普通签到触发的三个档位分别是 100／300／1200 两，补签触发不补发银两；声望分别为 0／20／100 点。禁用和跨月不补记，15 日原路不可混用。Core 策略独立绑定确切玩家、存档和月份，并限制每月原单数。同一玩家同月同档最多一个原单；同一结案日确实触发多个档位，只有仍属同一玩家和原存档、月份及触发日才允许各自记账。恢复和重放须逐项核对原回执、分录、范围与锁定值，不能以换存档、重做资格或不同来源重复发放。

3 日由补签触发时，钱包原单可只证明应付银两／声望皆为 0：无空分录、余额/版本不变、无资产广播或待投影。钱包原单不证明经验、物资已发或礼包已领。本批未运行构建、测试或 BDS。
#### Isolated 3/7-day original supplies

`/ecore streak-pack status 3|7` reads the current Shanghai civil month's authenticated original material order.
The private Host material leg can preflight and attempt the operator-approved **plain items only** in that same original; no standalone player claim is registered.
It requires the existing isolated world marker and private exact policy approval above, a direct authenticated
Survival/Adventure client, an eligible real Life original, and enough distinct empty main-inventory slots for
the full package. Neither currency, experience, reputation nor full tier closure is exposed here.

Commerce 032 journals every exact item/quantity and empty-slot-to-original-payload plan in one transaction
before any engine call. Life 036 independently records one admission per player, Shanghai civil month, and
tier. Only two fresh stages in one game-thread invocation allow writes; a partial write, exception, negative
review, or one-sided database restore never authorizes another attempt. An in-memory item or an expected
payload hash never counts as saved. Operators should keep inventories and the validation world controlled to
avoid unrelated identical plain items entering the observed slots.

For each line independently, an authorized Owner uses the existing native parcel audit detail and records
a review of the actual same-world, same-player, same-slot saved inventory, followed by an independent cold
reload export. The private Commerce config path
`streak-package-review-v1/<SHA256 of exact review.txt bytes>/` must contain:

- `before.slot`: exact bytes `bds-empty-slot-v1` from the verified previous empty slot, with no added newline.
- `saved.slot` and `reload.slot`: byte-identical canonical `bds-le1:<lowercase hex SaveToDisk NBT>` of
  the planned stack, or the canonical empty marker when recording independently verified non-delivery.
- `save.trace` and `reload.trace`: independent capture evidence from those two operations. They must differ.
- `review.txt`: UTF-8 LF with no BOM and exactly these ordered fields:
  `version=1`, `player`, `world`, `parcel`, `slot`, `attempt`, `attempt_sha256`, `decision`,
  `save_trace_sha256`, `reload_trace_sha256`, `saved_at_ms`, `reloaded_at_ms`. Each field is a
  `key=value` line ending with LF. The save timestamp must follow the original attempt and the
  reload timestamp must be later. The Owner review references the exact directory digest and current attempt hash.

The system hashes and ties these exported files to the immutable line; the Owner must obtain them from real
saved data and the separate reload, not recreate them from a live process or the expected stack. It does not
automatically export BDS database records. Only when *every* package line has its own verified positive review
does the current-month source report the material package saved. No default package contents or policies are
installed. The 30-day `《江湖月帖》` remains policy-only until an exact reviewed native written-book
template/codec is available; no cosmetic rename or substitute is delivered.

### 连签 3 / 7 日补给包：整批交付验证范围

- `/ecore streak-pack preflight 3|7` 只读核对本人的自然月里程碑原资格、独立钱包与经验批准、当前原版经验值，以及真实隔离档中经审定补给包的全部独立空槽。仅在三端全部通过时出具同一真人会话有效 60 秒的确认码。
- `start 3|7 <确认码> confirm` 重查本人、当月、实际存档、批准及同一政策摘要，先固定唯一开办原单。随后才可联系同一笔钱包、物资和原版经验原单。任何已阶段化、未知或改变的原单不以新键重发。补签引起的里程碑不发银两；补签 3 日零银两／零声望是可核验的真原单，不是伪造到账。
- `status 3|7` 不发奖；`close 3|7 confirm` 只在原钱包、独立保存重载后的经验及每个物资格的原保存证据全部一致时写原结案。3/7 日只使用经审定的普通原版物资。15 日档没有物资，使用独立的完整原账和经验结案路径。
- 30 日《江湖月帖》仍为政策审核：没有验证合格的原版署名书页序列化／入包证明，不用其他物品或银两冒充。未提供运营者物资、价格或正式服授权默认值。


### 知己名称检索

本人档案的知己名录新增完整在线名称查找，不公开在线名单。Host 在当前同一已认证表单会话内解析唯一实际名称，Life 再核对确切稳定玩家键、已登记档案、隐世及双向屏蔽；选择确认时重新解析，不接受另一个同名玩家或已离线目标。仅内部表单保留匹配键，不显示对方知己码。直接的 `friends request player:<稳定键>` 仅向已知非隐世、未屏蔽的身份发出普通书帖，不证明其在线、不公开身份资料；原知己码路线仍独立有效。声望容量、邀请上限、双向确认和幂等沿用原规则。仍需真实客户端回归。
