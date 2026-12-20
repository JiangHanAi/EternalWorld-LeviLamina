# 构建工具与排错

主流程见[构建与打包](../BUILD.md)。版本来自 [build-lock.json](build-lock.json)。脚本从仓库根目录执行，使用 PowerShell 7 和 Python 3.10 或更新版本。

## 修改版本后同步

1. 核对运行版本、配方仓库提交、归档摘要和 [Xmake 声明](../xmake.lua)。升级引擎时检查服务端和客户端版本差别、运行数据、预链接和 EnTT 布局。更新 Actions 时同时核对 [动作锁](../.github/actions-lock.json)与两个工作流中的固定提交。
2. 执行 `python -B tools/sync_docs.py --write`。脚本只替换标记区，人工维护的说明、测量值和历史验收记录保持原样。
3. 执行 `python -B tools/sync_docs.py`。默认只检查。若有差异，先核对源配置及 SDK 头文件，再生成文档并审阅 Git 差异。
4. 执行 `python -B tools/test_migrations.py`。它用 Python 自带的 SQLite 在临时空库逐步升级、回滚、备份恢复和重放。正式编译的 SQLite 由 Xmake 和域测试单独覆盖。
5. 完整重建并取同一次构建的包和证据，按[隔离服指南](../docs/ISOLATED_QUICKSTART.md)重新验收。

## 常见故障

| 现象 | 处理 |
|---|---|
| 工具或依赖选中了旧版本 | 在干净目录重跑准备脚本，检查版本化目录、环境变量和输出。不要复用另一套 SDK 的编译缓存 |
| 归档或配方摘要不符 | 停止构建。核实固定提交和上游来源，重新获取匹配的归档。保留校验 |
| 子构建解析到错误配方 | 查看 `Test-Recipes.ps1`。两种缓存顺序都必须选中同一棵配方树。检查 expected-lite 和 libhat 的固定来源 |
| 找不到区块或网络符号 | 核对 LL 头文件、基岩版运行数据和预链接版本。新目录下的生成头与旧版本可能同名而布局不同 |
| 只启用了 Core | 常规包为此默认值。八模块联调使用独立包和生成的私有配置 |
| 只有部分测试通过 | 先查 `artifacts/ci/test-manifest.json` 和第一个失败程序的输出，再看配置、编译、链接日志 |

## 本机便携回归

[Build-Portable](Build-Portable.ps1) 与 [Test-Portable](Test-Portable.ps1) 使用已在本机准备的 LLVM、MSVC、Windows SDK、匹配的 LL 源码和本地预链接数据。依赖布局见 [NativeToolchain](NativeToolchain.ps1)。历史记录里的便携环境不能直接证明新版已验证。仅改 Host 时可使用 `-HostOnly` 复查未变更模块的摘要。缺少任一依赖时请使用 Windows Actions 的完整构建。

构建脚本不部署或启动服务端。请勿将 `server`、`.deps`、`artifacts`、私有配置或真实玩家数据加入提交。
