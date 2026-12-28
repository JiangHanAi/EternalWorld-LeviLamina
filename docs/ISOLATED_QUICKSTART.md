# 永恒世界 · 内部八模块隔离验证（开发人员）

**试玩家时钟：** 使用包含本功能的新包生成新目录后，主手选中普通原版时钟，潜行并对准石头或圆石按使用，即可请求个人总菜单。不会授予管理员权限；手机对空使用不保证上报。详见[玩家操作说明](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/main/docs/SERVER_QUICKSTART.md#玩家怎么用钟打开总菜单)。


<!-- eternal:generated -->

Windows x64 · BDS **1.26.60.6** · LeviLamina **26.60.14** · 基岩版客户端 **1.26.60.5**

<!-- /eternal:generated -->

**如果你只是第一次装插件、想确认能开服，先看[服主安装指南](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/main/docs/SERVER_QUICKSTART.md)。** 从 v0.1.0-alpha.2 起，公开构建只提供完整标准包。本文仅供开发人员在本机生成和使用带验证 DLL 的临时八模块夹具；不应将它当作公开安装包。

使用独立且可丢弃的测试服，自备匹配的服务端与加载器。旧版 26.51 的 DLL、存档和数据库请留在原实例。更换版本前先停服，完整备份并验证能恢复。

**备份或排查已有新版隔离服：** [服主运维指南](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/main/docs/OWNER_READINESS.md)提供可选的只读体检、停服快照与独立目录恢复演练。此工具从仓库另行下载，不在内层 ZIP 中，也不替代本包的离线预检。

## 先核对构建批次

本指南适用于清单中 `name` 为 `Eternal`、`entry` 为 `EternalHost.dll` 的新包。`config/modules.json` 中的 `core` 必须指向 `modules/EternalCore.dll`。

历史 Alpha 1 使用 JiangHuWorld 目录，Windows 构建 58 及之后的新命名构建使用 Eternal。新手路线候选从 [Windows #71](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/50988940848) 开始；这些早期批次曾独立上传隔离产物，保留为历史证据；新批次从对应的同一提交构建内部夹具，见[测试报告](https://github.com/JiangHanAi/EternalWorld-LeviLamina/blob/main/TEST_REPORT.md)。核心可玩版从 [Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684) 开始，新增整包行囊、签到／补签／连签及悬赏原单菜单。公开 Alpha #74 是标准包、不是隔离包。各批次须使用各自构建的脚本与校验文件，不要手动改名或混装；换用新夹具时另建实例，旧目录、配置与数据保持原样。

## 准备插件

1. 在干净 Windows 工作目录检出目标构建的确切提交，按[从源码构建](../BUILD.md#从源码构建)完成九个生产 DLL、验证 DLL 和测试，执行 `python -B tools/package_isolated.py` 在本地 `dist/isolated/` 生成夹具；核对同名 SHA-256 并解压。新 Actions 不再上传该夹具。如果使用早期已保存的历史夹具，也必须核对其独立摘要；不要把标准包或 Phase 2 的单独验证 DLL 混装。
2. 在含本说明的目录打开 PowerShell，使用 Python 3.10 或更新版本执行下方命令。输出目录必须是全新的，放在服务器目录外。按提示在本机输入隔离服服主的真实 XUID。不要把它写进命令行或发送到聊天。
3. 生成器验证全部文件并生成 `staging/Eternal`。其中包含私有身份配置，请勿上传。它不会启动服务器、写入存档或自动替换任何插件。
4. 在全新、停服且只装有 LeviLamina 的隔离服务器，把生成的整个 `Eternal` 目录复制到 LeviLamina 加载的 `mods` 下。若你的环境已有 `plugins` 指向同一个 `mods`，只装一份。仅由 LeviLamina 加载 `EternalHost.dll`。不要单独注册内部模块。若已有同名目录，请换用空白测试环境。

```powershell
python .\prepare_isolated.py .\staging
```

## 先启动一次（只想联机体验可做到这里）

在测试服根目录用 `lip run` 或 `.\bedrock_server_mod.exe` 启动，只选一种。看到 `Server started` 后，在控制台执行 `ll list`、`ecore selfcheck`、`eternal status`；应该看到 `Eternal`、自检 PASS 和八个模块均为 enabled。随后用基岩版客户端进入该测试服。游戏里可先用 `/ecore life` 查看本人档案和签到状态。

签到登记不等于奖励已结算。未准备奖励与世界配置时，不要为了消除提示去打开正式资产开关，也别重复提交同一笔奖励。结束时输入 `stop`。

## 离线预检（验收人员可选）

以下命令使用内层 ZIP 附带的脚本，直接在解压目录运行。该脚本面向项目的 `MC_BDS_Native/server` 隔离布局，并从 `plugins` 读取插件清单，只允许 LeviLamina 与 Eternal。如果你的 lip 工作区只有 `mods`、没有指向同一目录的 `plugins`，不用改目录或复制第二份插件；按上节手动自检即可。将下方变量设为实际隔离服路径。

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

1. 检查 `ecore status` 和 `ecore selfcheck` 的输出前缀 `EternalCore`。`eternal status` 应显示 `EternalHost` 和八个 enabled 模块，`ll list` 中仅有 `Eternal`。两轮停服都要确认 Host 清理成功。
2. 单独启动此测试实例，使用两个独立认证的测试账号验证好友隐藏与恢复、切磋开关、菜单返回和重连。该脚本不会代替玩家登录。
3. 输入 `stop` 正常停服。记录构建提交、包摘要、运行版本与具体结果，剔除真实账号。还原时恢复同一份测试快照，切勿将验证 DLL 放入普通包。

## 包含范围

内部隔离夹具只替换 Core、Commerce、Management 三个模块，并更新构建元数据。标准安装包从不包含这些验证变体。配置生成器启用开发验证，保留 `validatedAssets=false`。它不提供正式价格、奖励、世界标记或处罚策略。依赖存档标记、运营授权和真实玩家的功能需要分别准备。

`isolated.json` 和 `payload/resources/build-info.json` 记录了对应的构建提交。如果校验失败，请重新取得同一次构建的完整文件。出现模块加载失败时检查版本、`config/modules.json` 和私有 `config/core/core.json`，不要通过关闭模块跳过故障。

## 26.60 升级专项复核

- 两名真实玩家分别登录、重连，核对身份和旧账。检查行走委托、原地五秒、移动后返回、跨维度与传送中断。需要确认移动前位置何时更新，缺少证据时不得计步或扣费。
- 测试普通与增强药剂、重复名称、管理时钟的手持与副手重复、死亡重载。检查已有命令或别名与菜单快捷入口冲突时的行为。
- 逐项测试天然铁矿、区块替换与重载、宅地边界、随机落点、风华资源包冲突与遗物拾取。只有同一玩家死亡时确证经过装备掉落入口的原件才有机会被保护。
- 当前服务端不提供经验球合并结果。即使配置了旧观测标记，也只提示不可用。经验球清点与拾取验证单独记录。
