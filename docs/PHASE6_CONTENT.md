# P6 内容基础：江湖告示

依据 v3.3.3 §§64–67、访问控制约定及公开需求追踪：江湖告示是总入口，公告不是另一个总入口。五个栏目共享同一个只读已发布服务：
江湖公告（notice）、江湖规矩（rules）、江湖须知（guide）、更新纪要（updates）和江湖活动（activities）。公告固定条目 current，始终至多有一个已发布版本。活动栏目可发布预告和结构化悬赏定义，不是委托计数或领奖系统。

## 启用与编辑

1. 模块默认禁用。受信运营人员在服主的私有运行配置中为 content 批准 core.player.read.v1 和 core.permission.check.v1，配置 Core 并为 content 启用模块。不要上传私有配置。没有 Core 审批时拒绝绑定。不会开启资产特性。
2. Core 认证的账号可执行 invoke content read。用法：invoke content read notice；invoke content read rules <条目>；invoke content read rules list [游标]。其他栏目命令同理。
3. 编辑操作要求 Core 判定当前账号有 ContentManage 权限，不能由命令参数冒充。草稿保存并非发布。用法：
   - invoke content edit draft <栏目> <条目> <当前草稿版本或0> <标题> | <正文> | <原因>
   - invoke content edit inspect <栏目> <条目>
   - invoke content edit publish <栏目> <条目> <待发布草稿版本> <当前公开版本或0> <原因>。例如：invoke content edit publish rules general 1 0 规则审阅已确认。
   - invoke content edit withdraw <栏目> <条目> <当前公开版本> <原因>
4. 草稿正文可输入字面 \n 保留段落。公开 C 接口把换行原样交给滚动 UI；指令返回单行。用户提供的颜色代码不解析，字体、渐变和动画由后续 Presentation 按权限实现。
5. 旧版本保留，最新草稿与线上指针分开；发布与撤回校验预期版本，重复请求只重放原回执。理由、操作人不透明 ID、时间和请求 ID 由 Content 私有库记录。真实运营内容应在服主审核后发布，不随构建自动加载。

## v3.3.3 公规待发布草稿（§66 摘译）

- 基本规矩：禁止外挂、透视、自动敲击或借助漏洞刷取利益；遇到严重漏洞应向管理团队报告。禁止恶意破坏、盗窃、辱骂、骚扰和刷屏。
- 建筑与宅地：重要财产应立宅地保护；未保护区域按事实裁定。不得以圈地妨碍他人，大型红石工程应控制负载，公共区域不得擅自破坏。
- 江湖交往：切磋须双方同意，不得借环境伤害绕过。交易禁止诈骗与冒充管理人员；不得借好友关系骚扰或伏击。

须知内容要反映实际启用功能。初入奖励、签到、遗物与宅地等规则须核对各模块状态后编入，不把规划写成现有玩法。公告、更新纪要和活动名称由运营者提供；新库初始为空。

## 模块集成

通过 SDK Content/content_abi.h 查询 EternalContent.Published（1.0）。按分类与 key 读取，按 key 游标分页；读到的是已发布版本、标题、正文与发布时间，没有草稿、审核人、内部身份或数据库指针。启动和停用沿用 Host 生命周期；停用后的旧表调用返回 EM_NOT_READY。将来主城牌、手册和管理时钟均应走这一权威，禁止另外保存一份已发布文案。

Host 现在提供只读 `/eternal handbook`。其五栏表单查询同一已发布服务，按 8 条分页，打开正文前重新查询；不向玩家显示草稿、角色数据或编辑指令。Content 默认关闭时不弹出空手册。可选的实体入口仅在明确绑定的隔离存档开放。

未完成：管理时钟、其他栏目编辑表单、其余四类可信进度、自动轮换及客户端验收。

## 游戏内公告编审台

`/ecore content-editor` 只处理正式的 `notice/current`。玩家必须有经过 Core 认证的有效会话和既有内容管理权限（ContentManage）；原版 OP 不会自动获得权限，也没有新增默认授权。每次重新预览、保存或发布都通过现有 `content edit` 授权链。表单在两分钟后失效，断线重连、Core 实例更换或权限撤销也会拒绝继续操作。

1. 首页展示最新稿件和两个版本号：最新草稿与当前公开。普通手册仍只读取已发布内容。
2. **编辑为新草稿**预填当前稿件。标题、正文和修改理由是独立文本输入；正文输入 `\n` 保留换行、`\\` 表示反斜线。标题/正文/理由分别限制为 120/1350/180 UTF-8 字节，整体还受 Core 现有 1800 字节入参限制。保存时锁定预览的草稿版本，写一个新修订，不发布。
3. **复核并发布**再次显示待公开的确切版本与正文，要求输入发布理由并明确确认。若最新草稿或当前公开版本在此期间有变化，发布失败且不改现有公开记录。显示成功必须收到对应版本回执，没有回执不自动重试。

版本、发布状态与原因审计仍由原有 Content 事务保存。此表单不会广播、撤回、编辑其他栏目、创建任务或发放奖励，也不复制公版资料库。尚未运行构建、BDS 或客户端验收，未实际发布任何公告。

### 公告审计历史（仅编审）

同一个编审台的「查看公告审计历史」读取 Content 私库里已经提交的 `notice/current` 草稿、发布、撤回事件，绝不列出其它条目。每次翻页、打开详情和返回，都沿用活跃会话与当前 ContentManage 检查。详情含版本、操作时刻（北京时间）、当时的前置版本、理由和实际关联的不可变修订；不向客户端返回操作者、请求 ID 或其他账号身份，也不读取其它模块数据库。详情中的草稿从不通过公开手册、已发布 C 服务或管理状态页泄露。

每页最多 6 条，单次最多扫描审计日志里的 128 条候选记录（可能混有其它栏目）。某段没有公告时仍可向前查阅；详情通过有效期两分钟、绑定当前编审账号及会话的随机票据定位；内部审计主键和账号标识不会离开模块，翻页游标也不是事件身份。查看历史不发布、不撤回、不发送、不给权限，不创建新表；此功能也没有运行构建和真实客户端验收。

## 隔离存档实体告示入口

维护人员可在已经由 `world-validation.json` 绑定、且根目录的 `.eternalworld-validation-id` 已与当前世界匹配的隔离测试存档中，额外放置私有 `config/content-notice-board-validation.json`。该文件由维护人员配置，源码、构建和启动都不会创建它。只接受以下键：

- `schema_version`：整数 `1`。
- `world_instance_id`：与已验证的同一存档标记完全相同。
- `notice_board`：单个整数元组 `[维度编号, x, y, z]`。只允许原生维度 0～2，运行时另以实际维度高度和已载入区块校验。

在配置点位放置原版讲台（`minecraft:lectern`），使用生存或冒险模式的已认证玩家靠近并用空手正常交互，不潜行。Host 通过固定 LeviLamina 版本的 [PlayerInteractBlockEvent](https://github.com/LiteLDev/LeviLamina/blob/v26.51.6/src/ll/api/event/player/PlayerInteractBlockEvent.h) 核对游戏线程、玩家会话、真实存档、维度、距离、准确位置以及当前方块类型。它打开和 `/eternal handbook` 相同的五栏只读表单；江湖公告仍固定读取已发布的 `notice/current`。讲台的玩家文字、书本、命名、物品 NBT 不参与身份、文章选择或指令执行。

仅在 Host 接受了打开请求时接管该次原版交互，并在极短窗口内抑制同一会话的重复空手点击。配置缺失或不匹配、玩家不符合条件、位置或方块不同、Content 不可用时不接管原版互动。未向服务器/存档写入配置、未改动板书，未在固定版本的 BDS 与手机端验收交互；命令仍可独立使用。

## 结构化悬赏定义（002）

按照 v3.3.3 §25–29，Content 维护运营者填写的规则定义，与进度、事件验证和结算隔离。新库不会预载或发布规格中的示例任务，迁移也不会生成奖励。带 commission- 前缀的 activities 条目必须由具备 ContentManage 权限的账号以结构化命令起草，并继续走现有版本检查、发布/撤回与原因审计：

    invoke content edit commission-draft activities <commission-id> <原草稿版本或0> <daily|weekly|event> <事件> <整数目标> <开始毫秒> <结束毫秒> <标题> | <正文> | <原因>
    invoke content edit inspect activities <commission-id>
    invoke content edit publish activities <commission-id> <待发布版本> <当前公开版本或0> <原因>
    invoke content read commissions <daily|weekly|event> [游标]
    invoke content read commissions get <commission-id>

时间使用 Unix 毫秒，窗口左闭右开。日常须覆盖北京时间 04:00 开始的完整一天，周常须覆盖周一 04:00 开始的完整一周；每个日常/周常窗口最多 3 条，活动须由运营明确开始和结束。发布过期定义会被拒绝。已公布的同 ID 规则在其生效窗口内只允许更新文案，不能替换事件、目标或时间；显式撤回后也不能用同 ID 在原周期重置规则。当前不是自动轮换器。

只允许 natural-log-broken、natural-iron-ore-mined、hostile-mob-defeated、overworld-distance-travelled、mature-crop-harvested。未来可信事件必须分别证明天然方块来源、合格的敌对目标归因、非传送的主世界移动及收获时作物成熟；背包里已经拥有多少物品不能证明进度。只有敌对击败具备 Host 原生来源，且只在显式授权的隔离测试存档启用。其他名称是定义约束，不表示对应事件已接线。

独立 SDK Content/commissions_abi.h 发布 EternalContent.Commissions 1.0，普通已发布告示 ABI 不变。按周期分页查询生效定义，或按 key + 已发布 version 取回同一不可变目标。历史定义可能已撤回或过期，不能单凭读到它就推进进度。Life 的敌对击败切片以经过验证的首次行为绑定版本和周期，不能从玩家参数、猜测或背包快照取数。参见 Life 的隔离存档说明。当前没有支付、XP、声望、发货或资格结果；其他计数 Hook、轮换器、领奖和验收均未完成。
