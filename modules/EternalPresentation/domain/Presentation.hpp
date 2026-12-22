#pragma once

#include "EternalSDK/UI/presentation_abi.h"
#include <array>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::presentation {
using Json = nlohmann::json;
struct Style {
    std::vector<std::string> colors;
    uint32_t stepMs{};
};
struct Motd {
    std::string id, title;
    std::vector<std::string> subtitles;
};
struct Poem {
    std::string id, line, author, title;
    std::vector<std::string> tags;
};
struct Particle {
    std::string effect;
    std::array<uint32_t, 5> counts{};
};

uint64_t dayKey(uint64_t utcMs) noexcept;
bool validFrame(const EpFrame& frame) noexcept;
std::string_view plain(EmUtf8View value, size_t maxBytes, bool optional=false, bool multiline=false);

class Model {
    uint32_t revision_ = 1, poemRevision_ = 0, subtitleSeconds_ = 6;
    uint32_t maxParticles_ = 6;
    bool playerClockMenu_ = false;
    std::vector<std::string> menuPriority_;
    bool particlesEnabled_ = true, firstLoginPoem_ = false;
    std::string lockedMotd_;
    std::vector<Motd> motd_;
    std::vector<Poem> poems_;
    std::map<std::string, Style> styles_;
    std::map<std::string, std::string> icons_;
    std::map<std::string, Particle> particles_;
    Json style(const char* token, const EpFrame& frame) const;
public:
    Model();
    static Model load(const std::filesystem::path& directory);
    Json theme() const;
    Json motd(const EpFrame& frame) const;
    Json poem(const EpFrame& frame) const;
    bool firstLoginPoemEnabled() const noexcept {return firstLoginPoem_ && !poems_.empty();}
    Json player(const EpPlayerView& snapshot) const;
    Json notice(const EpNotice& notice) const;
    Json particles(const EpParticleView& request) const;
};
}
