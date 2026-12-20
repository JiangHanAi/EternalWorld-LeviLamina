# 永恒世界 · 八模块隔离测试版

此包只用于可丢弃的独立测试服。目标为 Windows x64、BDS 1.26.60.6、LeviLamina 26.60.14 和基岩版客户端 1.26.60.5。自备匹配的服务端与加载器。不要指向正式世界、旧玩家存档或正式数据库。

## 准备插件

1. 从同一次成功的 Windows 构建下载 `EternalWorld-isolated-windows-x64`。解压外层文件，用 PowerShell 的 `Get-FileHash -Algorithm SHA256` 核对内层 ZIP 与同名校验文件，再解压内层 ZIP。主包与历史 Phase 2 验证夹具都不用再装。
2. 在含本说明的目录打开 PowerShell，使用 Python 3.10 或更新版本执行下方命令。输出目录必须是全新的，放在服务器目录外。按提示在本机输入隔离服服主的真实 XUID。不要把它写进命令行或发送到聊天。
3. 生成器验证全部文件并生成 `staging/Eternal`。其中包含私有身份配置，请勿上传。它不会启动服务器、写入存档或自动替换任何插件。
4. 在全新、停服且只装有 LeviLamina 的隔离服务器，把生成的 `Eternal` 目录复制到 `plugins` 下。仅由 LeviLamina 加载 `EternalHost.dll`。不要单独注册内部模块。若已有同名目录，请换用空白测试环境。

```powershell
python .\prepare_isolated.py .\staging
```

## 核对加载与重启

启动隔离服后执行 `ecore selfcheck`、`eternal status` 和 `ll list`。检查 selfcheck PASS、八个模块全部 enabled、只有一个 Eternal 插件。正常执行 `stop`，确认 Host 清理成功，再启动复查。使用两个独立登录的测试账号验证好友隐藏和恢复、切磋开关各自独立、菜单返回与重连。记录具体提交、包摘要和结果，避免记录真实账号。测试结束后正常停服，保持与正式服隔离。

该包将 Core、Commerce、Management 替换为同一提交的验证版，开启开发验证和八模块加载。隔离服主可以执行管理与测试操作。默认关闭 `validatedAssets`，没有提供真实价格、奖励、世界标记或处罚配置。八模块成功加载只覆盖已开放的入口。正式世界资产变更、登录回调、交付与玩家视觉效果各需独立验证。

## 文件与故障定位

`isolated.json` 和 `payload/resources/build-info.json` 记录候选提交。文件校验失败时请重新获取同一次构建。若启动时有模块失败，先检查版本、`config/modules.json` 和私有 `config/core/core.json`，保持八个模块必需的设置。不要把验证 DLL 复制进普通构建。要撤回本次测试，正常停止并移除独立测试实例即可。

## 在已有隔离环境运行回归

使用同一提交源码中的 `tools/real_bds_smoke.py`，在已配置好的 `MC_BDS_Native/server` 停服状态下运行。此命令会在指定隔离目录实际启动服务端两次，执行自检、禁用与重新启用、正常关闭，核对全部八个模块状态。请先确认目录内只有隔离测试世界，使用同一构建解压得到的 `isolated.json`。脚本不模拟客户端。

```powershell
python tools/real_bds_smoke.py --server <隔离服务器目录> --isolated-manifest <isolated.json路径>
```
