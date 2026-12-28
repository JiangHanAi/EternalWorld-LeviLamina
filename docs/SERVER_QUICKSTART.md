# 永恒世界：Windows 服主安装指南

这是一套 **Minecraft 基岩版服务端插件**。把它装到已经能运行 LeviLamina 的服务端里，不装到玩家客户端，也不需要自己编译。首次安装请用**空白测试服或停服后的副本**，不要直接动正在玩的世界。

**已有新版 `mods/Eternal` 的服，准备更新或排查？** 另看[只读体检、停服备份与恢复演练](OWNER_READINESS.md)。这是独立下载的可选工具，不影响普通包安装；旧 Alpha 不适用。

## 第一步：选一个包

| 你要做什么 | 到哪下载 | 解压后认哪个文件夹 |
|---|---|---|
| 首次安装最新公开 Alpha | [Releases：v0.1.0-alpha.2](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.2) → [统一 Windows x64 ZIP](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip) 与[同名 .sha256](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/download/v0.1.0-alpha.2/EternalWorld-8836ad9b857b7b93c2e71a87a542350363285f94-windows-x64.zip.sha256)（不是 Source code） | `Eternal`；来自 #83、`8836ad9`。 |
| 复查历史 Alpha 1 | [历史 Release](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1)，仅用于历史回归 | `JiangHuWorld`；不与新包混装。 |
| 复查历史 Alpha #74 和核心可玩版 #76 | [Alpha #74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74)、[Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684)；具体证据见[报告](../TEST_REPORT.md) | `Eternal`；历史批次，不与最新公开包混用。 |
| 下载最新完整主线安装包 | [Windows 构建记录](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml) → 选 **main** 上 `windows` 实际通过的运行 → Artifacts → `EternalWorld-windows-x64` | 解压外层 ZIP，再解压里面的 Windows x64 ZIP，得到 `Eternal`。 |
| 联调签到、钱庄等八模块路径 | 仍使用上述统一完整标准包，在独立测试服设置所需模块与权限；依赖验证 DLL 的开发测试走[内部验证指南](ISOLATED_QUICKSTART.md) | 验证夹具由同一源码在本地生成，不再提供独立下载，也不得装正式服。 |

**唯一标准包含 Host 与八个业务模块 DLL，但默认只启用核心。** 就算安装成功，也不会马上出现签到、钱庄、悬赏或首领菜单。开启模块不等于授权奖励。下载找不到时，先确认你打开的是有 **Artifacts** 的成功构建；仅文档检查的构建可能没有包，过期产物也不会出现在下载列表。对照包旁边的 `.sha256` 校验文件；见[校验步骤](../BUILD.md#选择安装包)。

## 第二步：确认服务端版本

| 要核对的东西 | 本项目验证使用的版本 | 在哪里看 |
|---|---|---|
| Windows 服务端（BDS） | **1.26.60.6** | 服务端控制台的 `Version:` |
| LeviLamina 加载器 | **26.60.14** | 启动日志，或 `mods/LeviLamina/manifest.json` |
| 玩家基岩版客户端 | **1.26.60.5** | 游戏主菜单的版本号 |

三个版本号不是一回事。先让**没加永恒世界插件**的服务端正常启动，再装插件。没装服务端的，从 [LeviLamina 的 Windows 安装指南](https://lamina.levimc.org/user_guides/install/)和 [lip 的服务器指南](https://levimc.org/lip/guides/running_server.html)开始；不要用“最新版本”代替上面的验证组合。

**如果你用 lip 装服：** `lip.exe` 是管理工具，隐藏的 `.lip` 是该服务端的安装记录。安装永恒世界时不需要删它们，也不要运行 `lip uninstall LeviLamina`。[官方目录说明](https://levimc.org/lip/reference/files.html#the-lip-directory)

## 第三步：安装统一标准包（开发验证夹具不走这步）

1. 在**目标服**的控制台输入 `stop`，等它退出。若该服已有数据，先备份整个实例。找到同时有 `bedrock_server_mod.exe`、`server.properties` 和 `mods` 的目录，这才是服务器根目录。
2. 将解压出的**整个插件目录**放进 `mods`（不要把 DLL 单独散放）。当前 Alpha.2 与历史 Alpha #74 均叫 `Eternal`，只有历史 Alpha 1 叫 `JiangHuWorld`。下面用新版举例：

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

3. 默认只测 Core。若要试普通钟，请跳过本条，改用下方「生存服起步预设」，二者不要叠加。默认方式：在插件的 `config` 里**复制** `modules.example.json`，副本命名为 `modules.json`。保留原来的示例文件。如果目标处已经有活动配置，不要直接覆盖。历史 Alpha 1 一定要用**旧包自己的**示例，它的核心 DLL 叫 `JiangHuWorldCore.dll`。
4. 第一次只测加载，**不用创建 `config/core/core.json`**。别把带空 `ownerXuid` 的 `core.example.json` 直接当成活动配置，也别为了让功能出现去开 `developmentValidation` 或 `validatedAssets`。需要真实服主身份和业务测试时，另开[独立隔离服](ISOLATED_QUICKSTART.md)。

> `mods` 是 LeviLamina 的加载目录。部分早期项目脚本会从 `plugins` 检查；如果那是指向同一 `mods` 的链接，只安装一份。没有该链接时，普通手动安装仍以 `mods` 为准，不要为了凑路径建一套重复插件。已装旧 Alpha 的实例也不要再叠装新版。

<a id="survival-clock-starter"></a>

### 可选：生存服起步预设（普通包，不要开全部权限）

默认安装仍只开 Core。假如你的第一步是让玩家拿钟进菜单，不是联调奖励，可用 **普通包 + 起步预设**：只启用 Core 与 Presentation，两个都要求加载成功；其他六个业务模块保持关闭。签到发奖、商城、悬赏、管理功能不因此开放。插件不会送钟。不适合拿旧服直接升级。

1. 下载同一次可信构建的普通包与校验文件，核对内层 ZIP 的 SHA-256，再解压到服务器之外；不要使用内部验证 DLL。支持主线构建 #70 或明确声明 `survival-clock-v1` 的新版。脚本只核对布局、映射和包内自述，不能代替下载校验。
2. 准备[服主工具的两份脚本](OWNER_READINESS.md)，在其工作目录运行。第一条只预检；第二条只往全新离线目录生成两份 JSON，不碰 DLL、Core 私有配置、服务器或世界。

```powershell
python -B tools/owner_readiness.py survival-preset --package 'D:\EW-download\Eternal'
python -B tools/owner_readiness.py survival-preset --package 'D:\EW-download\Eternal' --dest 'D:\EW-review\clock-starter'
```

3. 离线输出里的 `config/modules.json` 和 `config/presentation/presentation.json` 只供**全新、停服的测试实例**使用；保留包内 example，只在两项目标文件均不存在时按相同相对路径放置。如果存在活动配置、有 `.ew-incomplete` 标记或已在使用旧服，停止，不要覆盖。不要复制任何人的 `core.json`。用下一步的 `eternal status` 查 Core 与 Presentation 均已启用，然后由真实客户端验证普通钟。若要测试仍需开发验证资格的实际奖励，按[内部隔离验证](ISOLATED_QUICKSTART.md)同源码生成专用测试夹具。

## 第四步：启动并确认

在**该服根目录**打开 PowerShell，任选一种方式启动。若这套服务端由 lip 管理，优先用 `lip run`；也可以在 Windows 中直接运行 `.\bedrock_server_mod.exe`。不要同时用两种方式启动同一套服。

看到 `Server started` 后，在**服务端控制台**输入（不加斜杠）：

| 输入 | 正常结果 |
|---|---|
| `ll list` | 找到 `Eternal`；历史 Alpha 1 则叫 `JiangHuWorld`。 |
| `ecore selfcheck` | 输出含 `ABI selfcheck PASS`，表示核心自检通过。 |
| `eternal status` | 普通包默认只有 `core:enabled`；若选用了生存服起步预设，则另有 `presentation:enabled`。隔离配置才期望八个都启用。 |

这些只确认**插件正常加载**，不代表签到奖励已经到账或存盘。实际进服用基岩版客户端，地址和端口看这套服自己的配置及启动日志；**本机地址 `127.0.0.1` 不能给手机用**。如果你用的是 NetherNet，优先核对日志中的服务端监听地址和端口，不要拿另一套服的端口来连。测完在控制台输入 `stop` 正常退出。

## 玩家怎么用钟打开总菜单？

当前 Alpha.2 已包含核心可玩版新增的行囊与奖励操作；历史公开 Alpha #74 已含普通钟入口，历史 Alpha 1 不含。内部隔离验证可按同源码生成新测试目录并打开钟表菜单，不再提供独立发布包。用普通包或旧配置时，不能只启用 Core：服主需启用 Presentation，在其 `config/presentation/presentation.json` 增加布尔字段 `"player_clock_menu": true`，保留已有字段并重启。文件不存在时，最小内容是 `{"schema_version":1,"revision":1,"player_clock_menu":true}`。各玩法仍需对应业务模块和本服配置，菜单不会替服主授权。

1. 用正常生存玩法获得一个原版**时钟**（不要在铁砧改名），放快捷栏并选为主手。无需领取专用物品；插件不会送钟、收钟或动背包。
2. 生存或冒险模式下，**先潜行，再对准石头或圆石按“使用/交互”**，不是挖掘。预期出现「江湖快捷菜单」，第一项是「今日签到 · 奖励与连签」。对空使用能否触发取决于客户端；没反应就用石面，或输入 `/eternalmenu`。手机按键和手势需实机验收。
3. 选签到先看本人的原记录，再明确确认；选公共驿站前需松开潜行并站直；若设备使用切换式潜行，可退出表单，站直后输入 `/eternalmenu`。只有服主已经开放的免费地标才能传送。关掉菜单不产生订单。**普通钟不开管理台**，受保护的管理时钟和手册指南针仍走各自原有流程。

### 第一趟怎么玩：手册 → 签到 → 驿站 → 委托

用普通钟或 `/eternalmenu` 打开「新手路线 · 初入永恒」（签到下方）。四站可以按顺序走，也可跳过未开放的一站。路线书签属于本次登录，只记录已请求过的入口，不证明读完、领取、到站或完成任务；重新连接会清空书签，但原签到回执和真实委托记录不会被重置。

1. **手册**：进入已发布的江湖手册，先读本服规矩。从手册首页可回路线。不强制绑定电子手册，不代确认阅读。
2. **签到**：查看本人本周期的未登记／待结算／已结算状态。要登记须明确确认；待结算只核对原回执，路线不自动登记、补发或增加连签。
3. **驿站**：先站直并松开潜行，再选本服开放的免费地标。进入驿站不会立即传送，点地标才尝试移动；只有验证到达落点（含已在落点）才显示「本次已核对到站」。若传送结果不明，不自动重试。重开路线可继续。
4. **第一条委托**：在日常、周常、活动中依次找当前已发布且开放的第一项，同分类按现有目录键序；进入时再核对同一版本。按原页面的目标行动，可查本人已核验进度。不自动接取或发奖；没有有效条目就提示稍后再来。这里只推荐当时在期的原委托，不保证一直是同一条。

仅启用 Core 和 Presentation 的钟表预设不会开放业务模块。手册与委托需要 Content，签到和本人任务进度需要 Life，驿站需要 World 及专门配置的安全免费地标；不要为跑路线开启资产写入。真实 PC、手机、实际到站与任务完成仍应在同一候选隔离服验收。

**菜单有提示怎么办？** 「模块未开启」表示未装载该功能；「模块未就绪」表示加载或配置未就绪。「奖励待结算」是已有签到登记，不是到账。若客户端报告界面忙，先关闭其他界面再试；钟表不强制刷新正在显示的表单。从总菜单打开的「江湖档案」「江湖告示」「江湖悬赏堂」主页有“返回快捷菜单”；从签到详情可先退到档案。关窗或“界面忙”不会自动弹出下一张表单；其他页面仍可关掉后用钟表或 /eternalmenu 重开。服主可选配[菜单入口排序](../modules/EternalPresentation/README.md#玩家快捷菜单排序)。

**只想看一点状态：** 在总菜单选「开启个人轻量浮条」，在屏幕下方查看本人的签到状态与生命。再次点该项关闭，也可输入 /ecore hud off。只对当前连接有效，不会改服务器侧边计分板；出现「签到待核对」时，请进签到页看本人记录。

## 遇到问题，先查这里

**核心可玩版（从 #76 对应的源文件树开始）**：在钟表总菜单可进入本人行囊、签到奖励与连签、历史补签以及悬赏堂。行囊的四件物资在全部必要空格预检后预留独立槽位；显示待核验时查原单，不盲目重复点击以求发奖。补签按本人原漏签日，3/7/15 日奖励按原资格；30 日月帖暂不开放交付。[行囊说明](STARTER_ITEM_PICKUP.md) · [Life 详细规则](PHASE4_LIFE.md)。#76 的单一 PC 普通签到已观察到账并两次保存重载吻合，但 Owner 正式凭据复核尚未提交；其他真实客户端用例仍待验，切勿为测试随意启用正式资产权限。

| 现象 | 先检查 |
|---|---|
| 启动了服务器，但 `ll list` 没看到插件 | 启动的是不是刚安装的那个目录；`mods/Eternal/manifest.json` 是否多套了一层目录；有没有错用旧包或漏复制 `modules.json`。 |
| `ecore selfcheck` 不通过或核心加载失败 | 核对服务端、LeviLamina 版本，以及同一包的宿主与核心 DLL。看日志第一条插件错误，不要从另一批包补 DLL。 |
| 插件正常，进游戏却没有签到或钱庄 | 普通包默认只开 Core，不是装坏。在独立测试服用统一标准包配置所需模块、授权和世界；需要验证 DLL 的路径另按内部验证指南准备。 |
| 客户端连不上 | 先确认看到 `Server started`，再查端口、客户端版本、在线认证和白名单。若是在另一台设备上，别填 `127.0.0.1`。 |
| 想从旧 Alpha 更新 | 停服并备份，先在副本里用一整套新包验证；不要改旧 DLL 名强行升级，也不要覆盖旧存档。见[迁移与回滚](../MIGRATION.md)。 |

报错时可在 [GitHub Issues](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues) 提供包名或构建号、三项版本、执行步骤和脱敏错误。不要上传 XUID、完整存档、私有配置、凭据或原始日志。
