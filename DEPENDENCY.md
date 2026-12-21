# 运行版本与构建依赖

安装时以目标 ZIP 内的 `resources/build-info.json` 为准。下表来自当前分支的 [构建锁](tools/build-lock.json)、插件清单和 SDK 头文件。旧版 [Phase 1 工具链记录](docs/toolchain-lock.json) 保留原始来源与校验限制，供历史追溯。

<!-- eternal:generated -->

| 项目 | 构建目标 | 核对位置 |
|---|---|---|
| JiangHuWorld | 0.1.0-alpha.1 / windows-x64 | [插件清单](packaging/JiangHuWorld/manifest.json) |
| 服务端与客户端 | BDS 1.26.60.6 / 客户端 1.26.60.5 | [官方版本对照](https://levimc.org/LeviLamina/versions/) |
| LeviLamina | 26.60.14 | [锁定源码](https://github.com/LiteLDev/LeviLamina/tree/9a5a19c926acf78118e0bb93c5e02276d64f114b) |
| 服务端符号数据 | v26.60.6-server.21 / prelink 0.8.8 | [上游发布](https://github.com/LiteLDev/bedrock-runtime-data/releases/tag/v26.60.6-server.21) |
| LLVM clang-cl | 22.1.8 / C++20 / MD | [LLVM](https://github.com/llvm/llvm-project/releases/tag/llvmorg-22.1.8) |
| Xmake | 3.1.3 | [Xmake](https://github.com/xmake-io/xmake/releases/tag/v3.1.3) |
| 构建规则 | levibuildscript 0.6.1 / SymbolProvider 1.3.0 | [工程配置](xmake.lua) |
| EnTT | ENTT_SPARSE_PAGE=4096 | [配方仓库](https://github.com/LiteLDev/xmake-repo/tree/0a80a1c7d628d993c4dbae85a94a6c1957265ab2) |
| SQLite | 3.55.0 | [官方源码压缩包](https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip) |
| nlohmann/json | 3.12.0 | [上游源码](https://github.com/nlohmann/json/tree/v3.12.0) |

Module ABI **1.0** · Core API **1.0** · EternalCore.Phase2Api **1.8**

<!-- /eternal:generated -->

## 升级与回退

1. 按官方版本对照同时选择 BDS、客户端和 LeviLamina。检查固定版的服务端数据、预链接工具、EnTT 布局、原生事件与头文件路径。当前跟随 [LeviLamina 的 Windows 构建](https://github.com/LiteLDev/LeviLamina/blob/v26.60.14/.github/workflows/build.yml) 选用 LLVM 22 系列，使用 MSVC ABI、动态 CRT 与 Windows SDK。
2. 先在空目录构建。准备脚本核验归档摘要、官方构建配方及补丁前后的内容，再执行依赖选择测试。固定的工作流动作另见 [Actions 锁](.github/actions-lock.json)。可运行 `python -B tools/sync_docs.py --write` 更新标记区，命令不会下载依赖或修改版本锁。
3. 旧组合为 BDS 1.26.51.1 和 LeviLamina 26.51.6。新版调整了头文件目录、EnTT 稀疏页和区块写入接口。不要把 26.51 的 Host、模块 DLL、引擎头文件或预链接数据混入新版。使用[独立实例](docs/ISOLATED_QUICKSTART.md)验证新版。
4. 回退时关闭新实例。恢复旧版引擎、插件、配置、世界和业务数据库的同一份快照。先核对账本、身份和物品，再重新开放登录。不要用旧二进制直接打开已经升级的数据。

仅 Host 链接引擎。内部 DLL 依赖 EternalSDK，禁止直接引入旧版脚本运行时或访问其他模块的私有库。BDS、LeviLamina 二进制和微软工具链由使用方另行取得。见[第三方声明](THIRD_PARTY_NOTICES.md)。
