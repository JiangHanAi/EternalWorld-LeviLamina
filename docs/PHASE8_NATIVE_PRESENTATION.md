# P8 · 游戏内只读呈现

在隔离测试服配置中显式启用 EternalPresentation 后，玩家可主动输入 `/eternal presentation`：

- **首页**通过 Presentation 的主题和手册接口显示品牌标题、副标题与调用玩家本人的游戏显示名。
- **今日诗笺**显示当前服务日的已配置条目。没有诗库时显示空状态，不编造内容，也不记录为首登已读。
- **服名与副标语预览**读取当前公开配置帧，以两行显示；它不改变真实服务列表。
- **屏幕浮条 / 中央提示**各向发起操作的玩家发送一次基岩版展示包。没有定时器、广播或跨玩家投递。

关闭界面不产生操作。子页的返回按钮重新查询已启用服务；它只允许本地资源包路径的图标。打开与每次回调都由 Host 守护有效生命周期，不保留模块服务指针或玩家指针。主界面不显示未接入的余额、声望、称号、签到状态，也不读取管理配置、待发布文稿或其他玩家数据。该命令不替代 Phase 6 的 `/eternal handbook`。

## 江湖告示的主题联动

`/eternal handbook` 的首页、分页列表和文章页可选择消费同一套 P8 主题。标题、正文、一般按钮、返回按钮与公告正文各取对应调色板的首个色值；原生表单仅在打开时着色，不在后台刷新或反复弹出。公告入口和返回按钮只使用配置中通过校验的 `textures/` 本地贴图路径，其余布局、分页、取消与返回行为不变。

主题未启用、无法读取或相关值无效时保留原有无主题界面。P6 仍是公告和文章唯一权威，只读取已发布内容。主题不会改变发布状态、编辑权限或将存储的正文当作格式码执行，也不新增后台、HUD 或服务器列表更新。

## 个人浮条（默认关闭）

- `/ecore hud on` 开启，`/ecore hud off` 停止，`/ecore hud status` 查看本人状态。只接受已经由 Core 和真实客户端身份双重核对的玩家会话，控制台、模拟玩家及未认证会话不可用；Presentation 模块需先由服主显式启用。
- 每次只向本人发送 `SetTitlePacketPayload::TitleType::Actionbar`。由引擎实时获取维度、向下取整的坐标与当前/最大生命，若数值不可用则不显示。没有余额、声望、签到、在线列表等未接入字段，不为浮条额外授予权限、生成资产或查询别人。
- 沿实际 ServerLevel tick 分片刷新，每 300ms 一片、每片最多 8 人，最多 32 个会话。无订阅时不遍历引擎玩家；实际渲染前重新验证本人会话和 Core 实例。关闭、断线、会话替换或 Host 停用时注销；重登必须本人重新开启。关闭时不发送全屏清除包，最后一条提示由客户端自然消失，不干扰别的标题。
- 不写配置、私有存档或玩家库，不广播，也不触及真实服务器列表/MOTD。桌面与手机实际显示、占用其他 ActionBar 信息的体验、负载与停用仍需隔离服验收。

使用固定 LeviLamina v26.51.6 的 [SimpleForm](https://github.com/LiteLDev/LeviLamina/blob/v26.51.6/src/ll/api/form/SimpleForm.h) 和 [SetTitlePacketPayload](https://github.com/LiteLDev/LeviLamina/blob/v26.51.6/src/mc/network/packet/SetTitlePacketPayload.h) 定义。尚未执行构建或启动 BDS；手机/桌面实际显示、控制器取消、重复启用、公告和玩家状态的权限化联动仍需验证。游戏数据 HUD、首登展示和持久去重、真实 MOTD 热更新，以及风华持久资产与全服装备仍不在此适配器内；配置示例仍默认关闭。

## 单次个人风华预览（仅隔离测试存档）

这是视觉验证入口，不是购买、解锁、装备或多人可见的风华系统。默认不会注册；在已经通过 WorldValidation **实际路径及标记**核验的隔离存档，运营者可在私有 `config/presentation-particle-preview.id` 放入同一存档标记。程序不会生成该文件。Presentation 也须显式启用，并在其 `presentation.json` 中开启粒子、将 `ink` 样式绑定到确切的 `minecraft:basic_portal_particle`（五阶数量字段沿用既有规范；此入口一律只申请一粒）。任何其他标识均不发送。

在经过认证的生存/冒险模式玩家本人输入 `/ecore particle-preview` 时，仅向该玩家发送一次固定版本 [SpawnParticleEffectPacket](https://github.com/LiteLDev/LeviLamina/blob/v26.51.6/src/mc/network/packet/SpawnParticleEffectPacketPayload.h)。允许的粒子来自 [Mojang 原版样例的单粒子发射器](https://github.com/Mojang/bedrock-samples/blob/main/resource_pack/particles/basic_portal.json)，不需要添加新资源或定制 Molang。不会生成服务器实体、添加属性或扣减银两。

同一世界观察 20 个真实 tick 间隔；样本过旧或低于 16 TPS 时跳过。仅在主世界白昼、不被遮挡且亮度与区块状态通过核验时允许发送。每次最多一粒，每人五秒、全服一秒限额。没有持续监听玩家位置、循环发包或向其他玩家广播。未构建、启动或在手机端验收，未实际配置或发送。


## 首次完成登录：今日诗笺（默认关闭）

只在 Presentation 已启用、维护人员主动配置了完整的 `poems.json`，并且私有 `config/presentation/login-poem.json` 含整数 `schema_version: 1` 及布尔 `enabled: true` 时开放。不存在该文件、标志关闭或没有已配置的诗库时，不开启原生发送；不自动复制/加载 `poems.example.json`。本批次没有创建、修改或启用真实运行配置。

- Host 只接收经 Core 接受且当时未初始化的真实登录候选；已在线玩家的启动扫描不算登录。候选仅在后续服务器 tick 观察到同一活跃、已初始化且不再加载的玩家，并重验 Core 实例与会话代际后处理，只向该连接发送诗句与署名。没有群发、带出账号标识或推送给离线玩家。
- 来源仍是 Presentation 的 `poem` 模型，按上海 04:00 服务日选取。默认只读预览不占用首登机会。私有持久库用同一玩家最新服务日作为下界：先提交预留，再允许调用游戏私聊接口；跨重启、重复事件和服务日回拨均不重发。最多每游戏 tick 办理一条，也不会把超时离线候选留到后来补发。
- 接口记录 `didAttempt` 仅表示已尝试调用引擎发送，并不证明客户端收到。若预留后链路失败、退出或崩溃，不自动重发；若私库不可用则不发送，风物预览仍可用。功能尚未在锁定版 BDS 和手机端验收。
