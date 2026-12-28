# 新手路线表单组件冒烟测试

本夹具通过极小的测试替身收集真实 LifePanel 与 CommissionHall 发出的按钮和回调；不连接游戏、不验证 BDS ABI 或 PC/移动端。不要将 `shims/` 加入插件正式编译的包含目录。建议在开发机从仓库根目录运行（C++20，未定义 NDEBUG，`JSON_INCLUDE` 指向含 nlohmann/json.hpp 3.12.0 的目录）：

```sh
t=tests/Fixtures/newcomer-forms
g++ -std=c++20 -I"$t/shims" -Ihost/EternalHost/native -Ihost/EternalHost -Isdk/EternalSDK/include -I"$JSON_INCLUDE" "$t/route_forms.cpp" -o "$TMPDIR/newcomer-form-smoke"
"$TMPDIR/newcomer-form-smoke"
```

覆盖原单签到确认/取消/重放、委托的公开版本与周常回退、撤回/不可用/空目录不生成委托。路线布局、默认/自定义菜单次序和会话票据另由项目既有 PresentationTests 回归。到站状态、真实服务端、界面和客户端输入仍需同一候选的实机验收。

核心可玩版扩展：整包状态、原日签到/补签、连签确认、悬赏原单确认与恢复，以及取消、重复点击与失效回执。CoreRewardFormTests 为合成表单夹具，非真实客户端。
