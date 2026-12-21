# 开发入口

[当前状态](../CURRENT_STATUS.md) · [开发交接](HANDOFF.md) · [需求](REQUIREMENTS.md) · [功能与缺口](FUNCTIONAL_INTEGRATION.md)

1. 在 [Host](../host/JiangHuWorldHost) 对接引擎。原生事件先核对会话、线程和存档。内部模块只使用 [EternalSDK](../sdk/JiangHuWorldSDK/README.md) 的公开契约。
2. 业务实现在 [modules](../modules) 下各自维护。Core 签发身份与授权，拥有银两和声望账本。其他模块只保存自己的申请、进度及原回执引用。
3. 对照[数据所有权](../DATABASE.md)同步编号 SQL、域实现和恢复测试。优先核对同一原单，遇到存盘结果不明时保留待核对状态。
4. 按[构建指南](../BUILD.md)跑分类测试和打包回读，再在[独立服务端](ISOLATED_QUICKSTART.md)验证。真实玩家资料、私有配置、存档和原始日志只保存在本机。
