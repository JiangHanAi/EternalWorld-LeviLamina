# 服主工具：先体检，再在空目录演练恢复

适用范围：新版 **Windows + `mods/Eternal`**，不支持历史 Alpha 的 `JiangHuWorld`。这是可选工具，不在插件 ZIP 内，不改变正常安装步骤。

1. 已有源码：在对应版本的源码仓库根目录打开 PowerShell。
2. 只有插件 ZIP：从本仓库的同一版本下载两个脚本原文件：[owner_readiness.py](../tools/owner_readiness.py) 和 [prepare_isolated.py](../tools/prepare_isolated.py)。保留文件名，都放到一个独立工作目录的 `tools` 子目录里；然后在工作目录（`tools` 的上一级）打开 PowerShell。只运行下面的 `owner_readiness.py` 命令，不需要运行 `prepare_isolated.py`，也不要把脚本放进 `mods`。
3. 执行 `python --version`，确认是 Python 3.10 或更新版本。脚本不需要 `pip install`，下方命令两种方式通用。

工具不会启动或停止 BDS，不会发奖、审批、处罚或覆盖原服。**不要**把快照、原始日志或带身份的配置传到 GitHub。

想要**普通包 + 玩家钟表入口**而不是八模块隔离服？使用[生存服起步预设](SERVER_QUICKSTART.md#survival-clock-starter)；默认只预检，指定新目录才会生成两份配置。

## 1. 查的是哪一套服？

选那个同时包含 `bedrock_server_mod.exe`、`server.properties` 和 `mods/Eternal` 的根目录，而不是解压包目录、源码仓库或旧 Alpha 的 `JiangHuWorld` 目录。下面路径只是例子。安装先看[服主指南](SERVER_QUICKSTART.md)。

```powershell
python -B tools/owner_readiness.py health --server 'D:\BDS-test'
```

它读取**活动**模块清单、原生插件清单、DLL 是否存在和钟表设置。只显示服主身份的格式是否有效，不显示身份值。配置只启用 Core 时，普通钟不应被判为可用。退出码 0 表示所检查的静态配置没有提示；2 表示有提示或未能检查。半安装、旧命名和坏文件不是“零问题”。要确认模块实际运行，请在同一服控制台看 `eternal status` 与 `ecore selfcheck`。**静态体检不能证明发奖成功。**

## 2. 同一时间点备份世界和插件账本

1. 选一个不位于任何服务端、世界或源码仓库内部的**私有本机目录**作为父目录；确保有足够空间、无同步工具写入。目标子目录必须不存在。
2. 让玩家离线、完成正常保存，然后在控制台用 `stop` 停服；关闭守护程序的自动重启，并确认没有其他写库工具。不要通过强杀进程制造“停服快照”。工具在复制前后各检查一次本机 BDS 进程；无法查清或任一 BDS 仍运行时拒绝。正常停服和整个期间无其他写入仍由服主确认。
3. 运行：

```powershell
python -B tools/owner_readiness.py snapshot --server 'D:\BDS-test' --dest 'E:\Private-EW\before-upgrade' --confirm-stopped
python -B tools/owner_readiness.py verify --snapshot 'E:\Private-EW\before-upgrade'
```

范围为该实例的 **全部 `worlds/`、整个 `mods/Eternal/`（DLL、私有配置、模块数据库、WAL 与其他辅助库）、`server.properties`**。保留原有目录结构，包括空目录。复制后复查源与副本文件内容、相对路径与目录；输入输出重叠、重解析点或内容变化都会使操作失败。不自动清理失败产物，带 `.ew-incomplete` 的副本不能作为恢复来源。工具不证明快照来源受信，SHA-256 核对不能取代私有存储和访问控制。

这是**世界+插件数据快照，不是可启动的整服包**。Bedrock/LeviLamina 工具链、其他插件、外部资源包和它们各自的数据/配置要另行备份；不要用本工具跨服务器/版本合并玩家资料。此前的私有绝对路径、授权标记也不会被改写。

## 3. 看指定快照有哪些待办

`verify` 会验证文件并给出**这份快照的时间**和三个限定口径：Commerce 交付单处于“待核对”的数量、Management 等待审批的案件数量、已审批但**不等于已执行**的案件数量。脚本只在临时副本中读对应原库与 WAL，不向服务器或备份数据库写入。没库或架构不匹配显示“未知”，不是 0；不输出玩家、案由或订单号。此数不是全部签到/悬赏/账务异常数，不是在线队列，也不意味着应重新发放。服主在现有管理页面核对原订单与真实执行回执，不按计数写库。

## 4. 演练，而不是覆盖

```powershell
python -B tools/owner_readiness.py restore-new --snapshot 'E:\Private-EW\before-upgrade' --dest 'E:\Private-EW\drill-01'
```

`drill-01` 必须为全新离线目录；已存在目录一律拒绝，不就地回滚。恢复前后分别核对世界及插件数据的内容。随后若要实机验收，由服主另行准备**相同 BDS、LeviLamina 与插件版本**、必要的其他资源及隔离网络配置；防止原端口、私有绑定或存档路径指向生产。只在独立副本验证进入预期世界，以及一笔原订单可查、原物品仍在、未重复入账。只有这些检查通过才算恢复演练成功；原服与快照均保留不动。不要用“重新签到/补发物品”冒充对账。
