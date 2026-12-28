# Windows 构建与打包

[版本与依赖](DEPENDENCY.md) · [隔离服指南](docs/ISOLATED_QUICKSTART.md) · [测试分类](TESTING.md) · [故障排查](tools/BUILD.md)

**只想装插件？** 先看[服主安装指南](docs/SERVER_QUICKSTART.md)，不需要自己编译。本页面向需要选构建产物、校验 ZIP 或从源码出包的人。

## 先看运行了哪些检查

- `repository` 检查文档和依赖锁定信息，并扫描 Git 跟踪的公开内容。仅改白名单中的说明、协作模板或前置检查时，`windows` 可以跳过，这次运行不生成新包。
- `windows` 执行原生编译、分类测试和打包。源码、配置、迁移、打包所用文档、Windows 步骤有变化，或无法确认差异时，均需完整构建。手动构建与发布工作流调用也会完整执行。
- 两项结果都要核对。`skipped` 只表示跳过。需要产物时，从 `windows` **实际执行并通过**的运行中选取，确认版本、提交及摘要。实机验收单独记录。

## 选择安装包

新包的插件目录是 `Eternal`，入口为 `EternalHost.dll`，Core 的配置路径为 `modules/EternalCore.dll`。隔离包把同一批 `EternalCoreValidation.dll` 放到该核心路径。业务模块 ID、SDK 导出和数据库格式不变。

当前公开 [Alpha #74](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1-build.74) 是 `73223c5` 的标准包，最新核心可玩版 [Windows #76](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/runs/52057122684) 对应主线合并 `14fec10` 的相同源文件树；两者不能混用。新源码构建使用永恒世界命名。历史 [Alpha 1](https://github.com/JiangHanAi/EternalWorld-LeviLamina/releases/tag/v0.1.0-alpha.1) 的文件名、配置和校验值保留，按当时的发布说明操作。同名的历史 Windows 构建 58 也不是本次构建；按具体提交和摘要区分。

从 [Windows 构建](https://github.com/JiangHanAi/EternalWorld-LeviLamina/actions/workflows/build.yml)选择目标提交，确认整个工作流成功后再下载。每个包里的 `resources/build-info.json` 都记录实际构建提交、引擎和工具版本。PR 构建可能使用 GitHub 生成的合并提交，可核对它和分支提交的文件树。

| Actions 产物 | 用途 | 注意事项 |
|---|---|---|
| `EternalWorld-isolated-windows-x64` | 八模块隔离联调 | 包内有说明、离线配置生成器和校验清单。Core、Commerce、Management 为验证版 |
| `EternalWorld-windows-x64` | 常规插件包 | 一个 Host 和八个模块 DLL。默认仅启用 Core，生产资产能力保持关闭 |
| `EternalWorld-classified-test-evidence` | 对照测试结果 | 按 `source_commit` 和 `workflow_run_id` 找回同一构建 |
| `EternalPhase2Validation-windows-x64` | 早期 Core 消费者专项回归 | 不具备八模块测试环境 |

先解压 Actions 外层文件。在包含内层 ZIP 和同名 `.sha256` 文件的空目录中运行下列 PowerShell。命令只检查文件，不安装插件。

```powershell
$archives = @(Get-ChildItem -LiteralPath . -File | Where-Object { $_.Name -match '^(EternalWorld|JiangHuWorld)-.*\.zip$' })
if ($archives.Count -ne 1) { throw 'Expected one candidate ZIP' }
$archive = $archives[0]
$expected = (Get-Content -Raw -LiteralPath ($archive.FullName + '.sha256')).Trim()
$actual = (Get-FileHash -LiteralPath $archive.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
if ($expected -cne ($actual + '  ' + $archive.Name)) { throw 'Package verification failed' }
Write-Output $actual
```

## 从源码构建

使用干净的 Windows x64 工作目录。准备 PowerShell 7、Git、Python 3.10 或更新版本、MSVC C++ 工具、Windows SDK、7-Zip 和 Windows tar。准备脚本会下载锁定的构建依赖，需要联网。BDS 运行程序与世界存档由测试服另外提供。

在仓库根目录的同一 PowerShell 会话中执行。每步都应正常结束。

```powershell
$ErrorActionPreference = 'Stop'
python -B tools/sync_docs.py
if ($LASTEXITCODE -ne 0) { throw 'Documentation check failed' }
python -B tools/test_migrations.py
if ($LASTEXITCODE -ne 0) { throw 'Migration check failed' }
./tools/Prepare-CI.ps1
./tools/Test-PublicTree.ps1 -Staged
./tools/Build-Release.ps1
./tools/Test-Release.ps1
./tools/Package-Release.ps1
./tools/Package-Validation.ps1
python -B tools/package_isolated.py
if ($LASTEXITCODE -ne 0) { throw 'Isolated package failed' }
```

[Prepare-CI](tools/Prepare-CI.ps1)核对下载内容并准备固定的 Xmake 配方。[Build-Release](tools/Build-Release.ps1)按顶层 [xmake.lua](xmake.lua) 构建。[Test-Release](tools/Test-Release.ps1)执行分类测试，单个程序失败会汇总报告并阻止后续打包。依赖缺失或编译失败会立即终止。

| 位置 | 内容 |
|---|---|
| `artifacts/ci` | 配置日志、构建日志、`test-manifest.json` 和生产隔离扫描结果 |
| `bin/Eternal` | Host 和内部模块 DLL |
| `bin/validation` | 独立编译的验证 DLL |
| `dist` | 常规 ZIP 与 SHA-256 |
| `dist/isolated` | 已解压回读和运行八模块测试的隔离包 |
| `dist/validation` | Phase 2 专项测试文件 |

## 部署前

套件通过后仍需逐项完成[真实服务端与客户端检查](docs/ISOLATED_RELEASE_EVIDENCE.md)。启动前核对独立实例、服务端版本、加载器版本与测试包来源。停服后再替换文件。配置、世界、数据库、日志、工具链、BDS 及第三方运行库都不随插件公开发布。
