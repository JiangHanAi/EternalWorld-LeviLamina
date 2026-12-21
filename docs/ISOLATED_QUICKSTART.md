# 江湖世界 · 八模块隔离测试版

<!-- eternal:generated -->

Windows x64 · BDS **1.26.60.6** · LeviLamina **26.60.14** · 基岩版客户端 **1.26.60.5**

<!-- /eternal:generated -->

使用独立且可丢弃的测试服，自备匹配的服务端与加载器。旧版 26.51 的 DLL、存档和数据库请留在原实例。更换版本前先停服，完整备份并验证能恢复。

## 先核对构建批次

本指南适用于清单中 `name` 为 `JiangHuWorld`、`entry` 为 `JiangHuWorldHost.dll` 的新包。`config/modules.json` 中的 `core` 必须指向 `modules/JiangHuWorldCore.dll`。

仍在测试 Windows 构建 58 时，保留其 `Eternal` 目录、`EternalHost.dll` 和 `EternalCore.dll`。只用包内的说明、脚本及校验文件，不手动改名。换用新包时另建实例，旧目录、配置与数据保留在原处。两个插件不能并存。

## 准备插件

1. 从同一次成功的 Windows 构建下载 `JiangHuWorld-isolated-windows-x64`。解压外层文件，用 PowerShell 的 `Get-FileHash -Algorithm SHA256` 核对内层 ZIP 与同名校验文件，再解压内层 ZIP。主包与历史 Phase 2 验证夹具都不用再装。
2. 在含本说明的目录打开 PowerShell，使用 Python 3.10 或更新版本执行下方命令。输出目录必须是全新的，放在服务器目录外。按提示在本机输入隔离服服主的真实 XUID。不要把它写进命令行或发送到聊天。
3. 生成器验证全部文件并生成 `staging/JiangHuWorld`。其中包含私有身份配置，请勿上传。它不会启动服务器、写入存档或自动替换任何插件。
4. 在全新、停服且只装有 LeviLamina 的隔离服务器，把生成的 `JiangHuWorld` 目录复制到 `plugins` 下。仅由 LeviLamina 加载 `JiangHuWorldHost.dll`。不要单独注册内部模块。若已有同名目录，请换用空白测试环境。

```powershell
python .\prepare_isolated.py .\staging
```

## 离线预检

以下命令使用内层 ZIP 附带的脚本，直接在解压目录运行。脚本只接受独立的 `MC_BDS_Native/server` 目录，插件目录内仅保留 LeviLamina 和 JiangHuWorld。将下方变量设为实际隔离服路径。

```powershell
$server = Read-Host '请输入 MC_BDS_Native/server 的完整路径'
python -B ./real_bds_smoke.py --server "$server" --isolated-manifest ./isolated.json --preflight
```

预检只读，不启动服务端。它核对九个 DLL、引擎加载器版本、插件清单、八个必需模块的映射和验证策略。看到 PASS 后请另行检查 BDS 和客户端版本。未实际登录前，预检无法验证网络认证、游戏体验或存盘行为。

## 真实启停与双人检查

保持独立测试服停服，确认目录只含可丢弃的测试世界。下方命令会启动服务器两次，执行自检、停用与重新启用、正常停服和重启。日志写入当前目录下的 `local-evidence`，仅供本机核验，勿上传原始日志。

```powershell
python -B ./real_bds_smoke.py --server "$server" --isolated-manifest ./isolated.json --output ./local-evidence
```

1. 检查 `ecore status` 和 `ecore selfcheck` 的输出前缀 `JiangHuWorldCore`。`eternal status` 应显示 `JiangHuWorldHost` 和八个 enabled 模块，`ll list` 中仅有 `JiangHuWorld`。两轮停服都要确认 Host 清理成功。
2. 单独启动此测试实例，使用两个独立认证的测试账号验证好友隐藏与恢复、切磋开关、菜单返回和重连。该脚本不会代替玩家登录。
3. 输入 `stop` 正常停服。记录构建提交、包摘要、运行版本与具体结果，剔除真实账号。还原时恢复同一份测试快照，切勿将验证 DLL 放入普通包。

## 包含范围

隔离包只替换 Core、Commerce、Management 三个模块，并更新构建元数据。配置生成器启用开发验证，保留 `validatedAssets=false`。它不提供正式价格、奖励、世界标记或处罚策略。依赖存档标记、运营授权和真实玩家的功能需要分别准备。

`isolated.json` 和 `payload/resources/build-info.json` 记录了对应的构建提交。如果校验失败，请重新取得同一次构建的完整文件。出现模块加载失败时检查版本、`config/modules.json` 和私有 `config/core/core.json`，不要通过关闭模块跳过故障。

## 26.60 升级专项复核

- 两名真实玩家分别登录、重连，核对身份和旧账。检查行走委托、原地五秒、移动后返回、跨维度与传送中断。需要确认移动前位置何时更新，缺少证据时不得计步或扣费。
- 测试普通与增强药剂、重复名称、管理时钟的手持与副手重复、死亡重载。检查已有命令或别名与菜单快捷入口冲突时的行为。
- 逐项测试天然铁矿、区块替换与重载、宅地边界、随机落点、风华资源包冲突与遗物拾取。只有同一玩家死亡时确证经过装备掉落入口的原件才有机会被保护。
- 当前服务端不提供经验球合并结果。即使配置了旧观测标记，也只提示不可用。经验球清点与拾取验证单独记录。
