# EternalLife

新手整包、签到续结、原日补签与 3/7/15 日连签菜单已接通主线（PR #29）。仍只在明确批准的隔离存档允许资产操作，正式资产默认关闭；独立保存证明及 Owner 原单复核仍是结案条件。

P4 实施中，默认关闭。Life 只拥有自己的玩家引导、登记、经验累计及进度库，不写 Core 或其他模块的数据库，不直接生成银两、声望、物品或原版 XP。开发状态与边界见 [Phase 4 Life](../../docs/PHASE4_LIFE.md)。

天然铁矿委托要求同一次原生生成调用中的写入与读回证据。区块替换或卸载会清除临时证据，无法确认来源的旧矿不计数。详见[原生观察](../../host/EternalHost/native/LifeCommissionHooks.cpp)和[签到验收](../../tests/EternalLife/checkin_closure_tests.cpp)。
