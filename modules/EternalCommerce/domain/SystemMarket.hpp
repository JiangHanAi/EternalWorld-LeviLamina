#pragma once

#include <array>
#include <charconv>
#include <cstdint>
#include <istream>
#include <limits>
#include <string>
#include <string_view>

namespace eternal::commerce {

// A server-operated catalog, not a player listing. Prices are minor units per item.
// Guard against direct buy/recycle cycles using the upper bounds of the published
// recycle reference ranges, rounded upwards. Operators must separately supply the
// worst output of all applicable recipes (including custom server recipes).
struct MarketItem {
    std::string_view id;
    std::string_view label;
    std::string_view stall;
    std::int64_t directRecycleCeiling;
};
inline constexpr std::int64_t systemMarketOrderLimitMinor = 1000000;
inline constexpr std::array marketItems{
    MarketItem{"minecraft:bread", "面包", "食肆", 0},
    MarketItem{"minecraft:torch", "火把", "杂货铺", 0},
    MarketItem{"minecraft:iron_ingot", "铁锭", "杂货铺", 625},
    MarketItem{"minecraft:leather", "皮革", "杂货铺", 0},
    MarketItem{"minecraft:paper", "纸", "杂货铺", 0},
    MarketItem{"minecraft:ink_sac", "墨囊", "杂货铺", 0},
    MarketItem{"minecraft:oak_log", "橡木原木", "建材铺", 94},
    MarketItem{"minecraft:spruce_log", "云杉原木", "建材铺", 94},
    MarketItem{"minecraft:birch_log", "白桦原木", "建材铺", 94},
    MarketItem{"minecraft:jungle_log", "丛林原木", "建材铺", 94},
    MarketItem{"minecraft:acacia_log", "金合欢原木", "建材铺", 94},
    MarketItem{"minecraft:dark_oak_log", "深色橡木原木", "建材铺", 94},
    MarketItem{"minecraft:cobblestone", "圆石", "建材铺", 19},
};
struct MarketQuote {
    const MarketItem* item{};
    std::int64_t quantity{}, totalMinor{};
    explicit operator bool() const noexcept { return item != nullptr; }
};

class SystemMarket {
  public:
    // Rows: itemId unitMinor observedPlayerUnitMinor auditedRecipeCeilingMinor.
    // Absence means an empty catalog. Malformed data rejects every row in the
    // proposed snapshot; no partial allowlist or unchecked prices are exposed.
    bool load(std::istream& source) {
        std::array<std::int64_t, marketItems.size()> candidate{};
        std::string line;
        std::size_t lines = 0;
        while (std::getline(source, line)) {
            if (++lines > 128 || line.size() > 256) {
                prices_ = {};
                return false;
            }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::array<std::string_view,4> fields{};
            std::size_t count = 0;
            std::string_view row = line;
            if (lines == 1 && row.starts_with("\xef\xbb\xbf"))
                row.remove_prefix(3);
            while (!row.empty()) {
                const auto begin = row.find_first_not_of(" \t");
                if (begin == row.npos) break;
                row.remove_prefix(begin);
                if (row.front() == '#') break;
                const auto end = row.find_first_of(" \t");
                if (count == fields.size()) { prices_ = {}; return false; }
                fields[count++] = row.substr(0,end);
                if (end == row.npos) break;
                row.remove_prefix(end);
            }
            if (!count) continue;
            std::int64_t price{}, reference{}, audited{};
            const auto i = index(fields[0]);
            if (count != fields.size() || i == marketItems.size() || candidate[i] ||
                !integer(fields[1], price) || !integer(fields[2], reference) ||
                !integer(fields[3], audited) || reference <= 0 || price <= reference ||
                price <= audited || price <= marketItems[i].directRecycleCeiling ||
                price > std::numeric_limits<std::int64_t>::max() / 64) {
                prices_ = {};
                return false;
            }
            candidate[i] = price;
        }
        if (source.bad() || !source.eof()) { prices_ = {}; return false; }
        prices_ = candidate;
        return true;
    }

    MarketQuote quote(std::string_view id,std::int64_t quantity) const noexcept {
        const auto i = index(id);
        if (i == marketItems.size() || prices_[i] <= 0 || quantity < 1 || quantity > 64)
            return {};
        if (prices_[i] > systemMarketOrderLimitMinor / quantity) return {};
        return {&marketItems[i], quantity, prices_[i] * quantity};
    }

  private:
    static std::size_t index(std::string_view id) noexcept {
        for (std::size_t i = 0; i < marketItems.size(); ++i)
            if (marketItems[i].id == id) return i;
        return marketItems.size();
    }
    static bool integer(std::string_view field, std::int64_t& result) noexcept {
        if (field.empty()) return false;
        const auto parsed = std::from_chars(field.data(),field.data()+field.size(),result);
        return parsed.ec == std::errc{} && parsed.ptr == field.data()+field.size() && result >= 0;
    }
    std::array<std::int64_t, marketItems.size()> prices_{};
};
} // namespace eternal::commerce
