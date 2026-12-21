# 永恒世界：Windows 服主安装指南

这是一套 **Minecraft 基岩版服务端插件**。把它装到已经能运行 LeviLamina 的服务端里，不装到玩家客户端，也不需要自己编译。首次安装请用**空白测试服或停服后的副本**，不要直接动正在玩的世界。

**已有新版 `mods/Eternal` 的服，准备更新或排查？** 另看[只读体检、停服备份与恢复演练](OWNER_READINESS.md)。这是独立下载的可选工具，不影响普通包安装；旧 Alpha 不适用。

## 第一步：选一个包

| 你要做什么 | 到哪下载 | 解压后认哪个文件夹 |
|---|---|---|
| 先试公开 Alpha | [Releases：v0.1.0-alpha.1](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1) → Assets → Windows x64 ZIP（不是 Source code） | `JiangHuWorld`。它是改名之前发布的，并非下错包。 |
| 试新版命名，只验证能装、能启动 | [Windows 构建记录](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml) → 选 **main** 上 `windows` 实际通过的运行 → Artifacts → `EternalWorld-windows-x64` | 解压外层 ZIP，再解压里面的 Windows x64 ZIP，得到 `Eternal`。 |
| 联调签到、钱庄等八模块路径 | 同一构建的 `EternalWorld-isolated-windows-x64` → [八模块隔离测试指南](ISOLATED_QUICKSTART.md) | 用包内脚本生成 `staging/Eternal`，不要直接复制 `payload`，也不要装到正式服。 |

**普通包默认只启用核心。** 就算安装成功，也不会马上出现签到、钱庄、悬赏或首领菜单。隔离包是给测试用的，也不是把所有奖励自动打开。下载找不到时，先确认你打开的是有 **Artifacts** 的成功构建；仅文档检查的构建可能没有包，过期产物也不会出现在下载列表。对照包旁边的 `.sha256` 校验文件；见[校验步骤](../BUILD.md#选择安装包)。

## 第二步：确认服务端版本

| 要核对的东西 | 本项目验证使用的版本 | 在哪里看 |
|---|---|---|
| Windows 服务端（BDS） | **1.26.60.6** | 服务端控制台的 `Version:` |
| LeviLamina 加载器 | **26.60.14** | 启动日志，或 `mods/LeviLamina/manifest.json` |
| 玩家基岩版客户端 | **1.26.60.5** | 游戏主菜单的版本号 |

三个版本号不是一回事。先让**没加永恒世界插件**的服务端正常启动，再装插件。没装服务端的，从 [LeviLamina 的 Windows 安装指南](https://lamina.levimc.org/user_guides/install/)和 [lip 的服务器指南](https://levimc.org/lip/guides/running_server.html)开始；不要用“最新版本”代替上面的验证组合。

**如果你用 lip 装服：** `lip.exe` 是管理工具，隐藏的 `.lip` 是该服务端的安装记录。安装永恒世界时不需要删它们，也不要运行 `lip uninstall LeviLamina`。[官方目录说明](https://levimc.org/lip/reference/files.html#the-lip-directory)

## 第三步：安装普通包（隔离包不走这步）

1. 在**目标服**的控制台输入 `stop`，等它退出。若该服已有数据，先备份整个实例。找到同时有 `bedrock_server_mod.exe`、`server.properties` 和 `mods` 的目录，这才是服务器根目录。
2. 将解压出的**整个插件目录**放进 `mods`（不要把 DLL 单独散放）。新版目录叫 `Eternal`，公开 Alpha 叫 `JiangHuWorld`。下面用新版举例：

```text
服务器根目录/
├─ bedrock_server_mod.exe
├─ server.properties
├─ worlds/
└─ mods/
   ├─ LeviLamina/
   └─ Eternal/
      ├─ manifest.json
      ├─ EternalHost.dll
      ├─ modules/
      │  └─ EternalCore.dll（这里还有另外七个模块 DLL）
      └─ config/
         ├─ modules.example.json
         ├─ modules.json（按下一步创建）
         └─ core/
            └─ core.example.json
```

3. 在插件的 `config` 里**复制** `modules.example.json`，副本命名为 `modules.json`。保留原来的示例文件。如果目标处已经有活动配置，不要直接覆盖。旧公开 Alpha 一定要用**旧包自己的**示例，它的核心 DLL 叫 `JiangHuWorldCore.dll`。
4. 第一次只测加载，**不用创建 `config/core/core.json`**。别把带空 `ownerXuid` 的 `core.example.json` 直接当成活动配置，也别为了让功能出现去开 `developmentValidation` 或 `validatedAssets`。需要真实服主身份和业务测试时，另开[独立隔离服](ISOLATED_QUICKSTART.md)。

> `mods` 是 LeviLamina 的加载目录。部分早期项目脚本会从 `plugins` 检查；如果那是指向同一 `mods` 的链接，只安装一份。没有该链接时，普通手动安装仍以 `mods` 为准，不要为了凑路径建一套重复插件。已装旧 Alpha 的实例也不要再叠装新版。

## 第四步：启动并确认

在**该服根目录**打开 PowerShell，任选一种方式启动。若这套服务端由 lip 管理，优先用 `lip run`；也可以在 Windows 中直接运行 `.\bedrock_server_mod.exe`。不要同时用两种方式启动同一套服。

看到 `Server started` 后，在**服务端控制台**输入（不加斜杠）：

| 输入 | 正常结果 |
|---|---|
| `ll list` | 找到 `Eternal`；旧公开 Alpha 则叫 `JiangHuWorld`。 |
| `ecore selfcheck` | 输出含 `ABI selfcheck PASS`，表示核心自检通过。 |
| `eternal status` | 普通包应看到 `core:enabled`，其他模块默认未启用。隔离配置才期望八个都启用。 |

这些只确认**插件正常加载**，不代表签到奖励已经到账或存盘。实际进服用基岩版客户端，地址和端口看这套服自己的配置及启动日志；**本机地址 `127.0.0.1` 不能给手机用**。如果你用的是 NetherNet，优先核对日志中的服务端监听地址和端口，不要拿另一套服的端口来连。测完在控制台输入 `stop` 正常退出。

## 玩家怎么用钟打开总菜单？

此功能需要带有本次改动的构建，历史公开 Alpha 不含此入口。用**新构建的八模块隔离包**生成新测试目录后，钟表菜单已打开。用普通包或旧配置时，不能只启用 Core：服主需启用 Presentation，在其 `config/presentation/presentation.json` 增加布尔字段 `"player_clock_menu": true`，保留已有字段并重启。文件不存在时，最小内容是 `{"schema_version":1,"revision":1,"player_clock_menu":true}`。各玩法仍需对应业务模块和本服配置，菜单不会替服主授权。

1. 用正常生存玩法获得一个原版**时钟**（不要在铁砧改名），放快捷栏并选为主手。无需领取专用物品；插件不会送钟、收钟或动背包。
2. 生存或冒险模式下，**先潜行，再对准石头或圆石按“使用/交互”**，不是挖掘。预期出现「江湖快捷菜单」，第一项是「今日签到 · 奖励与连签」。对空使用能否触发取决于客户端；没反应就用石面，或输入 `/eternalmenu`。手机按键和手势需实机验收。
3. 选签到先看本人的原记录，再明确确认；选公共驿站前需松开潜行并站直；若设备使用切换式潜行，可退出表单，站直后输入 `/eternalmenu`。只有服主已经开放的免费地标才能传送。关掉菜单不产生订单。**普通钟不开管理台**，受保护的管理时钟和手册指南针仍走各自原有流程。

**菜单有提示怎么办？** 「模块未开启」表示未装载该功能；「模块未就绪」表示加载或配置未就绪。「奖励待结算」是已有签到登记，不是到账。若客户端报告界面忙，先关闭其他界面再试；钟表不强制刷新正在显示的表单。用完功能页，可退出后用钟表或 /eternalmenu 回到总菜单。

**只想看一点状态：** 在总菜单选「开启个人轻量浮条」，在屏幕下方查看本人的签到状态与生命。再次点该项关闭，也可输入 /ecore hud off。只对当前连接有效，不会改服务器侧边计分板；出现「签到待核对」时，请进签到页看本人记录。

## 遇到问题，先查这里

| 现象 | 先检查 |
|---|---|
| 启动了服务器，但 `ll list` 没看到插件 | 启动的是不是刚安装的那个目录；`mods/Eternal/manifest.json` 是否多套了一层目录；有没有错用旧包或漏复制 `modules.json`。 |
| `ecore selfcheck` 不通过或核心加载失败 | 核对服务端、LeviLamina 版本，以及同一包的宿主与核心 DLL。看日志第一条插件错误，不要从另一批包补 DLL。 |
| 插件正常，进游戏却没有签到或钱庄 | 普通包默认只开 Core，不是装坏。要测玩法另用隔离包，并按所测功能准备授权和世界配置。 |
| 客户端连不上 | 先确认看到 `Server started`，再查端口、客户端版本、在线认证和白名单。若是在另一台设备上，别填 `127.0.0.1`。 |
| 想从旧 Alpha 更新 | 停服并备份，先在副本里用一整套新包验证；不要改旧 DLL 名强行升级，也不要覆盖旧存档。见[迁移与回滚](../MIGRATION.md)。 |

报错时可在 [GitHub Issues](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues) 提供包名或构建号、三项版本、执行步骤和脱敏错误。不要上传 XUID、完整存档、私有配置、凭据或原始日志。
