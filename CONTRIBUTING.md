# 贡献指南

先看[当前阶段](CURRENT_STATUS.md)与[任务索引](TODO.md)。仓库采用 GitHub Flow，`main` 是唯一长期分支。每项修改围绕一个可验收的问题，限制在相关组件内。

## 从任务到合并

1. 先找[现有 Issue](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues)，避免重复建单。记录范围、完成条件、优先级和[里程碑](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestones)。P0 优先处理当前验收，P1 对应下一阶段开发或维护，P2 用于后续准备。P3–P10 是路线图阶段号。
2. 从最新 `main` 拉短分支，同一分支只由一个人或会话写入。功能用 `feature/编号-主题`，缺陷用 `fix/编号-主题`，紧急修复用 `hotfix/编号-主题`，重构用 `refactor/编号-主题`，文档和维护用 `docs/` 或 `chore/`。例如 `fix/7-signin-streak`。
3. 提交及 PR 标题采用 Conventional Commits，格式为 `类型(范围): 摘要`。例如 `fix(life): 避免重连后重复计算连签`。常用类型为 `feat`、`fix`、`refactor`、`docs`、`test`、`ci` 和 `chore`。
4. 工作未完成时开草稿 PR。说明变化、影响和风险，列出检查证据。仍需实测时写 `Refs #7`，验收条件全部满足且希望合并时自动关单才写 `Closes #7`。在[看板](https://github.com/users/JiangHanAi/projects/1)上从待规划、待开发、开发中推进到待验收，满足条件再标为已完成。
5. 核对变更文件和最新提交的必需检查，解决未结讨论后通过 PR 合入 `main`。个人维护允许自审。确认分支已合并且没有新提交后清理，后续修复另开分支。AI 接手遵守 [AGENTS.md](AGENTS.md)。

## 代码与数据

- 使用 C++20，跨模块遵循 C ABI，中文说明与英文标识符/错误码保持清楚。
- 先确认数据所有者与权限入口，再实现；不得另建权威余额或让客户端自报身份授权。
- 测试使用合成 UUID/XUID、临时数据库和隔离世界；不得提交真实玩家记录。
- 新能力只有真正实现并验证后才能置能力位。NOT RUN、PLANNED 和失败不得写为 PASS。
- 修复须有可复现用例，重要边界包括溢出、UTF-8、同键冲突、撤权、模块停用和崩溃恢复。
- 不提交 .deps、二进制、世界、数据库、日志、个人路径、密钥或运营配置。提交前运行公开扫描。
- 复制或修改上游代码需保留来源、版权与许可证；新增依赖更新工具链锁和第三方声明。

## 检查与版本

测试命令见[构建指南](BUILD.md)。Host 或 SDK 变化须完成布局、导出和生命周期回归，玩家功能另做客户端验证。按[测试报告](TEST_REPORT.md)区分构建批次、自动化与联机结果。

版本遵循语义化版本规则。以 `0.1.0-alpha.1` 为例，预发布迭代递增末尾序号，对应标签为 `v0.1.0-alpha.1`。变更先记在[未发布记录](CHANGELOG.md)。准备候选时对齐插件清单、构建版本、标签和同一提交的验收证据。

[现有发布工作流](.github/workflows/release.yml)仅支持手动选择已有的 `v0.x.y-alpha.N` 标签生成 Alpha 草稿。合并、建里程碑或完成任务都不会自动发布。Beta 和正式版须分别核对[发布条件](PRE_RELEASE_CHECKLIST.md)，另行确认版本和发布权限。

## 许可

提交自主代码视为同意按项目 MIT 条款贡献；第三方代码继续遵循原许可证。不要假定一个项目级 LICENSE 能覆盖已复制的上游内容。
