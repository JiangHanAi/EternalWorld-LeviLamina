# 本地隔离服目录

仓库只提供说明。为目标构建另备匹配的 BDS、加载器、运行数据和独立测试世界。核对[版本对照](../DEPENDENCY.md)，按[隔离服步骤](../docs/ISOLATED_QUICKSTART.md)准备插件。不要直接套用其他机器的端口、存档或登录配置。

- 停服后部署。只让 LeviLamina 发现 `JiangHuWorldHost.dll`，内部模块由 Host 管理。
- 在测试实例运行 `bedrock_server_mod.exe`，观察启动日志，再执行 `ecore selfcheck`、`eternal status` 和 `ll list`。隔离包应显示八个模块均为 enabled，`ll list` 中只有 `JiangHuWorld`。Windows 构建 58 继续使用包内旧名及脚本。
- 输入 `stop` 正常退出，核对终止清理和进程退出码，再重启验证。跨版本更新前先确认有可恢复的备份。
- 世界、插件二进制、日志、身份、私有配置和数据库均留在本地。历史测试见[早期实服记录](../docs/phase1.5-cloud-evidence.json)，新版验收见[测试报告](../TEST_REPORT.md)。
