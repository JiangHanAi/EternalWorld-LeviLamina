# P8 · 游戏内只读呈现

在隔离测试服配置中显式启用 EternalPresentation 后，玩家可主动输入 `/eternal presentation`：

- **首页**通过 Presentation 的主题和手册接口显示品牌标题、副标题与调用玩家本人的游戏显示名。
- **今日诗笺**显示当前服务日的已配置条目。没有诗库时显示空状态，不编造内容，也不记录为首登已读。
- **服名与副标语预览**读取当前公开配置帧，以两行显示；它不改变真实服务列表。
- **屏幕浮条 / 中央提示**各向发起操作的玩家发送一次基岩版展示包。没有定时器、广播或跨玩家投递。

关闭界面不产生操作。子页的返回按钮重新查询已启用服务；它只允许本地资源包路径的图标。打开与每次回调都由 Host 守护有效生命周期，不保留模块服务指针或玩家指针。主界面不显示未接入的余额、声望、称号、签到状态，也不读取管理配置、待发布文稿或其他玩家数据。该命令不替代 Phase 6 的 `/eternal handbook`。

使用固定 LeviLamina v26.51.6 的 [SimpleForm](https://github.com/LiteLDev/LeviLamina/blob/v26.51.6/src/ll/api/form/SimpleForm.h) 和 [SetTitlePacketPayload](https://github.com/LiteLDev/LeviLamina/blob/v26.51.6/src/mc/network/packet/SetTitlePacketPayload.h) 定义。尚未执行构建或启动 BDS；手机/桌面实际显示、控制器取消、重复启用、公告和玩家状态的权限化联动仍需验证。持续 HUD、首登展示和持久去重、真实 MOTD 热更新，以及风华资产与粒子发送仍不在此适配器内；配置示例仍默认关闭。
