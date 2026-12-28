# 开发与验收任务

在 [Issues](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues) 查看完成条件和实际结果。[开发看板](https://github.com/users/JiangHanAi/projects/1)按状态和优先级组织任务，没有看板访问权限时可直接查看[里程碑](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestones)。下列链接按执行顺序排列，任务关闭后仍可回查。

## [Alpha · 八模块隔离验收](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestone/1)

主线已合入新手四站与服主预设，Windows #71 已通过。使用同一构建的标准包与[内部隔离验证指南](docs/ISOLATED_QUICKSTART.md)创建全新实例；需要验证 DLL 时由对应源码本地生成夹具，不再独立下载。启停自检后，可先用一个真实账号测试普通钟和四站导航，再另测手机与双人奖励。以下任务仍开放，不以引导访问或 CI 代替真实证据。

1. [#6 实例与身份](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/6)　核验两轮启停、八模块和双人重连，复查授权及撤权。
2. [#7 签到](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/7)　逐项确认实际到账，再核对原服务日的连签。满包、迟到回执和重连都要覆盖。
3. [#8 悬赏](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/8)　区分天然铁矿、玩家放置与改写的方块，核对结算和重连防重。
4. [#9 首领](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/9)　核对双人归因、实际物品和重启后是否重复发奖。

公开记录仅保留[脱敏证据](docs/ISOLATED_RELEASE_EVIDENCE.md)。缺少环境、产物或玩家时，写明缺项，保持任务开放。

## [Beta · 玩法与运营闭环](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestone/2)

对照[路线图](ROADMAP.md)与[收尾清单](docs/RELEASE_CLOSURE.md)逐项检查。玩法实测继续覆盖断线、重复确认、满包与重启。

| 范围 | 任务 |
|---|---|
| 经济和成长 | [#10 商贸定价和交付](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/10) · [#11 补签和成长](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/11) |
| 世界和内容 | [#12 宅地、传送和遗物](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/12) · [#13 悬赏和 NPC](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/13) |
| 管理和展示 | [#14 处罚回执与时钟](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/14) · [#15 移动端、风华和 MOTD](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/15) |
| 战斗 | [#16 首领模板、反击和奖池](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/16) |

## [正式版 · 发布准备](https://github.com/JiangHanAi/EternalWorld-LeviLamina/milestone/3)

- [#17 迁移与回滚](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/17)　在副本按[迁移指南](MIGRATION.md)复核余额、物品和地契。
- [#18 负载与发布条件](https://github.com/JiangHanAi/EternalWorld-LeviLamina/issues/18)　汇总同一候选的证据并核对[开服检查](PRE_RELEASE_CHECKLIST.md)。发布和生产部署另行决定。
