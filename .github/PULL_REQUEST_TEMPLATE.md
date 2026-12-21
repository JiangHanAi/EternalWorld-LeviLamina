## Task / 关联任务

<!-- 使用 Refs #编号。只有全部条件均已满足时才使用 Closes #编号。 -->
- Issue / 任务及里程碑
- Scope / 涉及的模块和数据

## Problem and behavior / 问题与结果

<!-- 写明触发条件、原有行为、变更结果及回退方式。 -->

## Validation / 验证

<!-- 分项记录结果和证据。未执行写 NOT RUN 与原因，无关项写 N/A。不要贴玩家身份或原始日志。 -->

- Checks / 检查命令、Actions 链接及结论
- Candidate / 实际构建提交、版本和包摘要
- Real BDS / 隔离实例启停与服务端结果
- Clients / 双人操作、实际到账与重连结果
- Follow-up / 未覆盖风险、待办及交接人

## Public boundaries / 公共边界

- [ ] Host remains infrastructure only; modules communicate through EternalSDK.
- [ ] ABI ownership, version/capability checks and lifecycle revocation are preserved.
- [ ] Asset changes use Core authority, transaction/idempotency, receipt and replay contracts.
- [ ] No runtime data, credentials, proprietary server binaries or unreviewed copied implementation is added.
- [ ] Compatibility, current status and license notices are updated where applicable.
