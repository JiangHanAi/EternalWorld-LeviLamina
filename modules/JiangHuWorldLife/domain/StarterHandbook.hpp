#pragma once
#include <array>
#include <string_view>

namespace eternal::life {
struct StarterChapter {std::string_view title,text;};
// Account-bound edition 1. Public /eternal handbook remains the source for
// published server-specific rules; these chapters explain the personal flow.
inline constexpr std::array starterHandbookV1{
    StarterChapter{"开卷 · 认清自己的回执",
        "在 /ecore life → 新手行囊查看本人回执。登记成功只证明申请存在，不证明银两或背包已经到账。"
        " ｜ 这本电子手册绑定当前游戏账号，重连后可在档案重新打开，不占背包格，也无须分享回执。"},
    StarterChapter{"行囊 · 核对交付",
        "银两以 Core 核验的原账为准，普通物品逐项核对。隔离验证入口仅在服主明确启用的测试存档可用。"
        " ｜ 背包界面已变化却显示待核验时，请保留现场并等待服主复查实际存档，不要反复确认。"},
    StarterChapter{"初入江湖 · 找到规矩与帮助",
        "使用 /eternal handbook 阅读该服已发布的公告、规矩和须知；江湖档案可查看本人签到与悬赏进度。"
        " ｜ 核对问题时只说明操作和时间，勿公开私密回执或会话信息。不确定是否到账时，先查原单。"}
};
}
