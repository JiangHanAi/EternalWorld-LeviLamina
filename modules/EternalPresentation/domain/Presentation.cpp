#include "Presentation.hpp"
#include "EternalSDK/UI/player_menu_layout.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <utility>

namespace eternal::presentation {
namespace {
constexpr uint64_t dayMs = 24ull * 60 * 60 * 1000;
constexpr uint64_t shiftMs = 4ull * 60 * 60 * 1000; // UTC+8, reset at 04:00 local
constexpr uint64_t maxEpoch = 253402300799ull * 1000 + 999; // 9999-12-31
constexpr size_t maxConfig = 256u * 1024u;
constexpr std::array<std::string_view, 16> colors{"black", "dark_blue", "dark_green",
    "dark_aqua", "dark_red", "dark_purple", "gold", "grey", "dark_grey", "blue",
    "green", "aqua", "red", "light_purple", "yellow", "white"};
constexpr std::array<std::pair<std::string_view, std::string_view>, 11> menu{{
    {"daily", "每日签到"}, {"bounty", "江湖悬赏"}, {"home", "我的居所"},
    {"friends", "江湖好友"}, {"travel", "游历江湖"}, {"invite", "邀约同行"},
    {"waypoint", "驿站地标"}, {"bank", "钱庄"}, {"renown", "江湖名望"},
    {"notice", "江湖公告"}, {"settings", "个人设置"}
}};
constexpr std::array<std::string_view, 6> particleIds{"sakura", "breeze", "frost", "ember", "ink", "gold"};

[[noreturn]] void invalid(const char* category) { throw std::invalid_argument(category); }
void require(bool x, const char* category) { if (!x) invalid(category); }

bool safe(std::string_view s, bool multiline) noexcept {
    for (size_t i = 0; i < s.size();) {
        const auto first = static_cast<unsigned char>(s[i++]);
        uint32_t c = first;
        uint32_t tail = 0, min = 0;
        if (first >= 0xc2 && first <= 0xdf) { c &= 0x1f; tail = 1; min = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { c &= 0x0f; tail = 2; min = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { c &= 0x07; tail = 3; min = 0x10000; }
        else if (first >= 0x80) return false;
        if (tail > s.size() - i) return false;
        while (tail--) {
            const auto d = static_cast<unsigned char>(s[i++]);
            if ((d & 0xc0) != 0x80) return false;
            c = (c << 6) | (d & 0x3f);
        }
        if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff) ||
            (c < 0x20 && !(multiline && c == '\n')) || (c >= 0x7f && c <= 0x9f) ||
            c == 0xa7 || c == 0x061c || c == 0x200e || c == 0x200f || c == 0xfeff ||
            (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069)) return false;
    }
    return s.find("[-YEST-]") == std::string_view::npos;
}
bool shortId(std::string_view id) noexcept {
    return !id.empty() && id.size() <= 48 &&
        std::all_of(id.begin(), id.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        });
}
bool resource(std::string_view value, bool icon) noexcept {
    if (value.empty() || value.size() > 128 || value.find("..") != value.npos) return false;
    if (icon ? !value.starts_with("textures/") || value.size() == 9 || value.ends_with('/')
             : value.find(':') == value.npos || value.starts_with(':') || value.ends_with(':') ||
               value.find(':') != value.rfind(':')) return false;
    return std::all_of(value.begin(), value.end(), [icon](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
            c == '.' || (icon ? c == '/' : c == ':');
    });
}
void keys(const Json& j, std::initializer_list<std::string_view> allowed) {
    require(j.is_object(), "Expected configuration object");
    for (auto it = j.begin(); it != j.end(); ++it)
        require(std::find(allowed.begin(), allowed.end(), it.key()) != allowed.end(), "Unknown configuration key");
}
uint32_t number(const Json& value, uint32_t min, uint32_t max) {
    require(value.is_number_unsigned(), "Expected unsigned integer");
    const auto n = value.get<uint64_t>();
    require(n >= min && n <= max, "Number outside allowed range");
    return static_cast<uint32_t>(n);
}
std::string string(const Json& value, size_t max, bool allowEmpty=false) {
    require(value.is_string(), "Expected text");
    const auto& s = value.get_ref<const std::string&>();
    require((allowEmpty || !s.empty()) && s.size() <= max && safe(s, false), "Invalid plain UTF-8");
    return s;
}
std::string id(const Json& j) {
    const auto s = string(j, 48);
    require(shortId(s), "Invalid identifier");
    return s;
}
std::vector<std::string> strings(const Json& j, size_t min, size_t max, size_t bytes) {
    require(j.is_array() && j.size() >= min && j.size() <= max, "Invalid text list");
    std::vector<std::string> result;
    for (const auto& item : j) result.push_back(string(item, bytes));
    return result;
}
Json readJson(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (status.type() == std::filesystem::file_type::not_found) return nullptr;
    if (ec || !std::filesystem::is_regular_file(status)) throw std::runtime_error("Cannot open configuration");
    std::ifstream source(path, std::ios::binary);
    if (!source) throw std::runtime_error("Cannot read configuration");
    std::string raw(maxConfig + 1, '\0');
    source.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    require(!source.bad() && source.gcount() <= static_cast<std::streamsize>(maxConfig), "Configuration too large");
    raw.resize(static_cast<size_t>(source.gcount()));
    std::map<int, std::set<std::string>> names;
    auto validate = [&](int depth, Json::parse_event_t event, Json& entry) {
        require(depth <= 12, "Configuration too deeply nested");
        if (event == Json::parse_event_t::object_start) names[depth + 1].clear();
        if (event == Json::parse_event_t::key)
            require(names[depth].insert(entry.get<std::string>()).second, "Duplicate configuration key");
        if (event == Json::parse_event_t::object_end) names.erase(depth + 1);
        return true;
    };
    auto value = Json::parse(raw, validate);
    require(value.is_object(), "Expected configuration object");
    return value;
}
void version(const Json& root) { number(root.at("schema_version"), 1, 1); }
std::string liang(int64_t n) {
    auto out = std::to_string(n / 100);
    const auto cents = n % 100;
    if (cents) out += (cents < 10 ? ".0" : ".") + std::to_string(cents);
    return out + " 两";
}
} // namespace

uint64_t dayKey(uint64_t utcMs) noexcept { return (utcMs + shiftMs) / dayMs; }
bool validFrame(const EpFrame& f) noexcept {
    return f.struct_size == sizeof(f) && f.struct_version == EM_STRUCT_VERSION &&
        f.unix_ms <= maxEpoch && (f.flags & ~EP_ANIMATIONS) == 0 && f.reserved == 0;
}
std::string_view plain(EmUtf8View v, size_t cap, bool optional, bool multiline) {
    require(v.reserved == 0 && v.length <= cap && (v.length ? v.data != nullptr : optional), "Invalid view");
    const std::string_view s = v.length ? std::string_view(v.data, v.length) : std::string_view{};
    require(safe(s, multiline), "Invalid plain UTF-8");
    return s;
}

Model::Model() {
    styles_ = {{"body", {{"white"}, 0}}, {"heading", {{"gold"}, 0}},
        {"button", {{"white"}, 0}}, {"back", {{"grey"}, 0}},
        {"notice", {{"yellow", "gold"}, 1000}}, {"hud", {{"aqua"}, 0}},
        {"center", {{"gold", "yellow", "white"}, 600}},
        {"motd", {{"gold"}, 0}}, {"poem", {{"yellow"}, 0}}};
    motd_ = {{"journey", "永恒世界｜古风武侠生存", {"山河万里，皆是江湖", "一壶酒，一柄剑，一程江湖"}},
        {"survival", "永恒世界｜长期生存", {"一壶酒，一柄剑，一程江湖", "山河万里，皆是江湖"}}};
}

Model Model::load(const std::filesystem::path& directory) {
    Model config;
    if (const Json root = readJson(directory / "presentation.json"); !root.is_null()) {
        keys(root, {"schema_version", "revision", "theme", "icons", "motd", "particles", "player_clock_menu", "player_menu_priority"});
        version(root);
        config.revision_ = number(root.at("revision"), 1, UINT32_MAX);
        if (root.contains("player_clock_menu")) {
            require(root.at("player_clock_menu").is_boolean(), "Invalid player clock menu setting");
            config.playerClockMenu_=root.at("player_clock_menu").get<bool>();
        }
        if(root.contains("player_menu_priority")){
            auto keys=strings(root.at("player_menu_priority"),0,ui::player_menu::entries.size()-1,24);
            require(ui::player_menu::prioritize(keys).has_value(),"Invalid player menu priority");
            config.menuPriority_=std::move(keys);
        }
        if (root.contains("theme")) {
            const auto& theme = root.at("theme");
            require(theme.is_object(), "Invalid theme");
            for (auto it = theme.begin(); it != theme.end(); ++it) {
                auto style = config.styles_.find(it.key());
                require(style != config.styles_.end(), "Unknown theme token");
                keys(it.value(), {"colors", "step_ms"});
                auto list = strings(it.value().at("colors"), 1, 8, 20);
                for (const auto& c : list)
                    require(std::find(colors.begin(), colors.end(), c) != colors.end(), "Unknown native color");
                const auto interval = number(it.value().at("step_ms"), 0, 60000);
                require(list.size() == 1 ? interval == 0 : interval >= 250, "Invalid palette timing");
                style->second = {std::move(list), interval};
            }
        }
        if (root.contains("icons")) {
            const auto& icons = root.at("icons");
            require(icons.is_object(), "Invalid icon map");
            for (auto it = icons.begin(); it != icons.end(); ++it) {
                require(it.key() == "back" || std::any_of(menu.begin(), menu.end(),
                    [&](const auto& item) { return item.first == it.key(); }), "Unknown icon token");
                auto path = string(it.value(), 128);
                require(resource(path, true), "Invalid icon resource");
                config.icons_.emplace(it.key(), std::move(path));
            }
        }
        if (root.contains("motd")) {
            const auto& motd = root.at("motd");
            keys(motd, {"lock_id", "subtitle_seconds", "variants"});
            if (motd.contains("lock_id")) config.lockedMotd_ = string(motd.at("lock_id"), 48, true);
            if (motd.contains("subtitle_seconds"))
                config.subtitleSeconds_ = number(motd.at("subtitle_seconds"), 6, 120);
            if (motd.contains("variants")) {
                config.motd_.clear();
                const auto& variants = motd.at("variants");
                require(variants.is_array() && !variants.empty() && variants.size() <= 32, "Invalid MOTD list");
                std::set<std::string> unique;
                for (const auto& item : variants) {
                    keys(item, {"id", "title", "subtitles"});
                    auto key = id(item.at("id"));
                    require(unique.insert(key).second, "Duplicate MOTD ID");
                    auto title = string(item.at("title"), 96);
                    auto subtitles = strings(item.at("subtitles"), 1, 12, 120);
                    require(title.find(';') == title.npos &&
                        std::none_of(subtitles.begin(), subtitles.end(), [](const auto& text) {
                            return text.find(';') != text.npos;
                        }), "Invalid semicolon in server advertisement");
                    config.motd_.push_back({std::move(key), std::move(title), std::move(subtitles)});
                }
            }
            if (!config.lockedMotd_.empty())
                require(std::any_of(config.motd_.begin(), config.motd_.end(),
                    [&](const Motd& m) { return m.id == config.lockedMotd_; }), "Unknown MOTD lock ID");
        }
        if (root.contains("particles")) {
            const auto& p = root.at("particles");
            keys(p, {"enabled", "per_player_max", "styles"});
            if (p.contains("enabled")) {
                require(p.at("enabled").is_boolean(), "Invalid particle switch");
                config.particlesEnabled_ = p.at("enabled").get<bool>();
            }
            if (p.contains("per_player_max")) config.maxParticles_ = number(p.at("per_player_max"), 1, 12);
            if (p.contains("styles")) {
                const auto& styles = p.at("styles");
                require(styles.is_object(), "Invalid particle styles");
                for (auto it = styles.begin(); it != styles.end(); ++it) {
                    require(std::find(particleIds.begin(), particleIds.end(), it.key()) != particleIds.end(),
                            "Unknown particle style");
                    keys(it.value(), {"effect", "tier_counts"});
                    auto effect = string(it.value().at("effect"), 128);
                    require(resource(effect, false), "Invalid particle identifier");
                    const auto& counts = it.value().at("tier_counts");
                    require(counts.is_array() && counts.size() == 5, "Invalid tier counts");
                    Particle style{std::move(effect), {}};
                    for (size_t i = 0; i < 5; ++i) style.counts[i] = number(counts[i], 1, config.maxParticles_);
                    config.particles_.emplace(it.key(), std::move(style));
                }
            }
        }
    }
    if (const Json root=readJson(directory / "login-poem.json"); !root.is_null()) {
        keys(root,{"schema_version","enabled"});
        version(root);
        require(root.at("enabled").is_boolean(),"Invalid login poem opt-in");
        config.firstLoginPoem_=root.at("enabled").get<bool>();
    }
    if (const Json root = readJson(directory / "poems.json"); !root.is_null()) {
        keys(root, {"schema_version", "revision", "poems"});
        version(root);
        config.poemRevision_ = number(root.at("revision"), 1, UINT32_MAX);
        const auto& list = root.at("poems");
        require(list.is_array() && !list.empty() && list.size() <= 200, "Invalid poem list");
        std::set<std::string> unique;
        for (const auto& item : list) {
            keys(item, {"id", "line", "author", "title", "tags"});
            auto key = id(item.at("id"));
            require(unique.insert(key).second, "Duplicate poem ID");
            config.poems_.push_back({std::move(key), string(item.at("line"), 320),
                string(item.at("author"), 60), string(item.at("title"), 90),
                strings(item.at("tags"), 0, 8, 45)});
        }
        std::sort(config.poems_.begin(), config.poems_.end(), [](const auto& lhs, const auto& rhs) {
            return lhs.id < rhs.id;
        });
    }
    return config;
}

Json Model::style(const char* token, const EpFrame& frame) const {
    const auto& s = styles_.at(token);
    const auto phase = (frame.flags & EP_ANIMATIONS) && s.stepMs ? frame.unix_ms / s.stepMs % s.colors.size() : 0u;
    return {{"token", token}, {"color", s.colors[phase]}, {"palette", s.colors},
        {"phase", phase}, {"step_ms", (frame.flags & EP_ANIMATIONS) ? s.stepMs : 0u}};
}

Json Model::theme() const {
    Json tokens = Json::object(), buttons = Json::array();
    for (const auto& [token, style] : styles_) tokens[token] = {{"colors", style.colors}, {"step_ms", style.stepMs}};
    for (const auto& [key, label] : menu) {
        const auto icon = icons_.find(std::string(key));
        buttons.push_back({{"id", key}, {"text", label}, {"icon", icon == icons_.end() ? "" : icon->second}});
    }
    const auto back = icons_.find("back");
    return {{"schema_version", 1}, {"revision", revision_}, {"tokens", tokens}, {"player_clock_menu", playerClockMenu_}, {"player_menu_priority", menuPriority_},
        {"handbook", {{"title", "永恒世界"}, {"subtitle", "山河万里，皆是江湖。"}, {"buttons", buttons}}},
        {"back", {{"text", "返回"}, {"icon", back == icons_.end() ? "" : back->second}}},
        {"hud_defaults", {{"enabled", true}, {"visible_fields", EP_ALL_FIELDS}}}};
}

Json Model::motd(const EpFrame& f) const {
    const auto day = dayKey(f.unix_ms);
    const Motd* selected = &motd_[day % motd_.size()];
    if (!lockedMotd_.empty())
        for (const auto& m : motd_) if (m.id == lockedMotd_) { selected = &m; break; }
    const EpFrame sample{f.struct_size, f.struct_version, f.unix_ms, lockedMotd_.empty() ? f.flags : 0u, f.reserved};
    const auto index = (sample.flags & EP_ANIMATIONS) ?
        ((f.unix_ms + shiftMs) % dayMs) / (1000ull * subtitleSeconds_) % selected->subtitles.size() : 0u;
    return {{"schema_version", 1}, {"revision", revision_}, {"day_key", day},
        {"variant", selected->id}, {"title", selected->title}, {"subtitle", selected->subtitles[index]},
        {"locked", !lockedMotd_.empty()}, {"style", style("motd", sample)}};
}

Json Model::poem(const EpFrame& f) const {
    if (poems_.empty()) return nullptr;
    const auto day = dayKey(f.unix_ms);
    const auto& p = poems_[day % poems_.size()];
    return {{"schema_version", 1}, {"revision", poemRevision_}, {"day_key", day},
        {"heading", "今日诗笺"}, {"id", p.id}, {"line", p.line}, {"author", p.author},
        {"title", p.title}, {"tags", p.tags}, {"pool_size", poems_.size()}, {"style", style("poem", f)}};
}

Json Model::player(const EpPlayerView& p) const {
    require(p.channel >= EP_HANDBOOK && p.channel <= EP_NAMEPLATE && p.reserved == 0, "Invalid player view");
    require((p.available_fields & ~EP_ALL_FIELDS) == 0 && (p.visible_fields & ~EP_ALL_FIELDS) == 0 &&
        (p.player_flags & ~(EP_PLAYER_HUD_ENABLED | EP_PLAYER_HAS_CHECKED_IN | EP_PLAYER_IN_DUEL |
            EP_PLAYER_TAB_SUPPORTED | EP_PLAYER_CHECKIN_KNOWN)) == 0, "Invalid display flags");
    const auto who = plain(p.player, 96);
    const auto title = p.available_fields & EP_FIELD_TITLE ? plain(p.title, 96) : std::string_view{};
    if (p.channel == EP_NAMEPLATE) {
        const auto name = title.empty() ? std::string(who) : "[" + std::string(title) + "] " + std::string(who);
        return {{"schema_version", 1}, {"revision", revision_}, {"surface", p.channel},
            {"lines", Json::array({name})}, {"friend_broadcast", false}, {"style", style("body", p.time)}};
    }
    require(((p.available_fields & EP_FIELD_BALANCE) == 0 || p.balance_minor >= 0) &&
            ((p.available_fields & EP_FIELD_XP) == 0 || p.experience >= 0) &&
            ((p.available_fields & EP_FIELD_REPUTATION) == 0 || p.reputation >= 0), "Invalid player counters");
    uint32_t surface = p.channel;
    if (surface == EP_TAB && (p.player_flags & EP_PLAYER_TAB_SUPPORTED) == 0) surface = EP_ACTIONBAR;
    const bool handbook = surface == EP_HANDBOOK, welcome = surface == EP_WELCOME;
    constexpr uint32_t handbookFields = EP_FIELD_BALANCE | EP_FIELD_XP | EP_FIELD_REPUTATION | EP_FIELD_TITLE;
    const auto visible = p.available_fields & (handbook ? handbookFields :
        (p.player_flags & EP_PLAYER_HUD_ENABLED) ? p.visible_fields : 0u);
    auto lines = Json::array();
    if (handbook) lines.push_back("玩家：" + std::string(who));
    if (welcome) lines.push_back("欢迎回来，" + std::string(who) + "。");
    if (visible & EP_FIELD_BALANCE) lines.push_back("碎银几两：" + liang(p.balance_minor));
    if (visible & EP_FIELD_XP) lines.push_back("江湖经验：" + std::to_string(p.experience));
    if (visible & EP_FIELD_REPUTATION) lines.push_back("江湖声望：" + std::to_string(p.reputation));
    if (visible & EP_FIELD_TITLE) lines.push_back("当前称号：[" + std::string(title) + "]");
    if (visible & EP_FIELD_STREAK) lines.push_back("连签天数：" + std::to_string(p.streak_days));
    if (visible & EP_FIELD_DUEL) lines.push_back((p.player_flags & EP_PLAYER_IN_DUEL) ? "比武切磋中" : "未参与比武切磋");
    if (welcome && (p.player_flags & EP_PLAYER_CHECKIN_KNOWN) && (p.player_flags & EP_PLAYER_HAS_CHECKED_IN) == 0) lines.push_back("今日签到尚未领取。");
    return {{"schema_version", 1}, {"revision", revision_}, {"surface", surface},
        {"lines", lines}, {"friend_broadcast", (visible & EP_FIELD_FRIEND_BROADCAST) != 0},
        {"style", style(handbook || welcome ? "body" : "hud", p.time)}};
}

Json Model::notice(const EpNotice& n) const {
    require(n.channel >= EP_NOTICE_CHAT && n.channel <= EP_NOTICE_ACTIONBAR && n.reserved == 0, "Invalid notice");
    const auto body = plain(n.text, 2048, false, n.channel == EP_NOTICE_CHAT);
    return {{"schema_version", 1}, {"revision", revision_}, {"surface", n.channel},
        {"text", body}, {"style", style(n.channel == EP_NOTICE_CENTER ? "center" :
            n.channel == EP_NOTICE_ACTIONBAR ? "hud" : "notice", n.time)}};
}

Json Model::particles(const EpParticleView& p) const {
    require(p.tier >= 1 && p.tier <= 5 && p.tps_times_100 <= 2000 &&
        (p.flags & ~(EP_PARTICLE_ON | EP_PARTICLE_MOVING | EP_PARTICLE_DARK |
            EP_PARTICLE_OCCLUDED | EP_PARTICLE_VISIBLE)) == 0, "Invalid particle snapshot");
    const auto idValue = plain(p.style_id, 48);
    require(shortId(idValue), "Invalid particle ID");
    const auto item = particles_.find(std::string(idValue));
    uint32_t count = 0;
    if (particlesEnabled_ && item != particles_.end() && p.tps_times_100 >= 1600 &&
        (p.flags & EP_PARTICLE_ON) && (p.flags & EP_PARTICLE_VISIBLE) &&
        (p.flags & (EP_PARTICLE_DARK | EP_PARTICLE_OCCLUDED)) == 0 &&
        (p.time.flags & EP_ANIMATIONS) && ((p.flags & EP_PARTICLE_MOVING) || p.tier >= 3))
        count = std::min(item->second.counts[p.tier - 1], p.remaining_budget);
    return {{"schema_version", 1}, {"revision", revision_}, {"count", count},
        {"effect", count ? item->second.effect : ""}};
}
}
