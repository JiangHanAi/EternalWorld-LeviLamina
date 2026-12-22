# EternalPresentation · P8

实现可独立启用的纯渲染服务。生产示例配置仍关闭此模块；它不注册 BDS 命令、登录事件、网络包或实体钩子，不读玩家数据库，不直接改变钱币、签到、权限、称号所有权或粒子装备资格。

## 配置

在 Host 传给 presentation 的配置目录（通常是插件目录下的 `config/presentation/`）放置所需文件：

- 将仓库的 `config/presentation.example.json` 复制为 `presentation.json`，按需配置主题、手册图标路径、MOTD 和风华样式。不复制时使用程序内主题及 MOTD；风华资源默认未绑定。
- 将 `config/poems.example.json` 复制为 `poems.json`。示例仅展示一首格式样例，不是正式诗库；上线时需由内容负责人录入 100～200 首经核对且可使用的诗笺。无配置时诗笺返回 `EM_NOT_FOUND`。
- 两文件均要求 `schema_version: 1` 及正整数 `revision`；置入前先检查格式，提高 revision 后在下一次模块启用时重新加载。建议在上海 04:00 日界更换正式诗库，避免同一天在两次配置修订之间得到不同诗笺。坏文件、重复 JSON 键、重复条目 ID、未知字段、非法文本均拒绝启用。

MOTD 按上海 04:00 的同一日界轮换标题；每天从首条副标开始，启用动效者默认每 6 秒读下一条。设置 `lock_id` 后固定到指定变体的第一条副标。诗笺按 ID 排序后对同一个日期桶选取一首，固定版本下不依赖登录次数、玩家、重启或文件排列顺序。

风华可配置 `sakura` / `breeze` / `frost` / `ember` / `ink` / `gold` 的资源标识（命名空间格式）及五阶每次请求上限。模块不自带资源包、不假设引擎支持任何测试粒子。当总开关关闭、TPS 低于 16、不可见、遮挡、光线过暗、关闭动效或玩家禁用时，返回 0。粒子调用方还应遵守跨玩家预算、调度周期和已有资格限制。

### 玩家快捷菜单排序

可在已有的 `presentation.json` 中增加 `"player_menu_priority": ["orders", "bank", "station"]`；修改后按上文重新加载。示例显示顺序为「今日签到 → 我的订单与包裹 → 钱庄 → 公共驿站」，其余按钮保持原有相对顺序。省略该字段或填 `[]` 即恢复原顺序。「今日签到」始终第一、关闭按钮始终最后。该配置只排序，不隐藏或新增入口，也不会启用模块或发放任何资产。

可优先的 ID：`archive`（档案）、`bank`（钱庄）、`bounties`（悬赏）、`station`（驿站）、`market`（集市）、`shop`（商铺）、`orders`（订单）、`event-pass`（报名券）、`handbook`（告示）、`reputation`（名望）、`fenghua`（风华）、`compact`（轻量浮条）。重复、未知 ID、`checkin` 或命令都不是合法设置；修正配置后再启用。

## 消费契约

通过 Host 查询 `EternalPresentation.Render` v1.0，使用公开 `EternalSDK/UI/presentation_abi.h`。所有请求和结果头使用对应结构大小、`EM_STRUCT_VERSION`，嵌入的 `EpFrame` 也有自己的头。消费方在合法服务器线程传入 UTC 毫秒；在收到 `EM_LIMIT_EXCEEDED` 后依据 `required` 分配缓冲并用同一请求重试。停用后不得使用旧服务引用；重新启用后重新查询。

- `theme`：主题 token 及动画调色板、按顺序的手册入口、返回文案、配置的图标路径与 HUD 默认值。按钮路由、返回/取消与图标资源有效性由原生 UI 适配器负责。
- `player`：由调用方提供已授权玩家快照、可用字段及个人首选项。手册必显有数据的核心字段；ActionBar、Tab 和欢迎优先使用个人设置；Tab 不支持时回落 ActionBar。仅在来源确认签到状态时显示未签到提醒；称号名牌不会输出钱包等个人字段。
- `poem`：返回当前服务日 `day_key` 与诗笺。纯预览读取没有副作用。选择明确启用后的 [原生登录发送入口](../../docs/PHASE8_NATIVE_PRESENTATION.md#首次完成登录今日诗笺默认关闭) 另做持久预留与去重；有明确本人选择时，使用聊天、中央标题或静默。
- `motd`：分别返回标题和副标两段，拒绝分号、控制字符和原始格式码。Host 的[默认关闭的隔离服适配器](../../docs/PHASE8_NATIVE_PRESENTATION.md#隔离存档的实际服务器列表公告默认关闭)只消费真实的单个服务器名称字段，不写配置或 hook 底层 ping。公共服务器仍使用原有静态配置；线上的客户端表现尚未验收。
- `notice`：为聊天、中央、ActionBar 返回文本和 token/样式帧。调用者传入已发布公告或真实业务事件的授权文本，本模块不做第二套公告数据库；勿传入运营后台未发布信息。
- `particles`：返回效果资源 ID 与本次允许的数量；只计算预算，不生成粒子或变更装备。效果不可用时应隐藏。

输出是无游戏控制码的结构化 UTF-8 JSON；适配器将颜色和离散渐变转换成原生效果。包含玩家数据的输出只能交给已授权受众。热更新管理时钟、首登录持久去重、真实 HUD/MOTD/粒子发布及 BDS/手机兼容仍需集成验收。

## 汇总验收入口

`xmake b PresentationTests` 然后 `xmake r PresentationTests`。覆盖生命周期/失败重试、配置验证、缓冲边界、服务日、6 秒副标/静态锁定、HUD 开关与降级、诗笺稳定轮换、文本过滤及风华限额。当前风华预算由 Host 采样 20 个 tick 间隔。低于 18 TPS 时限流，低于 16 TPS 时暂停发送。见[频率实现](../../host/EternalHost/native/FenghuaCadence.hpp)与[测试记录](../../TEST_REPORT.md)。
