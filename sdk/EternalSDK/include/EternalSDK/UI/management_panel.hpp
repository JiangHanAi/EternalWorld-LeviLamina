#pragma once
#include <cstddef>
#include <cstdint>

namespace eternal::management::panel_contract {
inline constexpr std::uint32_t version=2;
inline constexpr std::uint32_t canAcknowledge=1u;
inline constexpr std::uint32_t canAppeal=2u;
inline constexpr std::uint32_t allActions=canAcknowledge|canAppeal;
inline constexpr std::size_t reasonMaxBytes=256u;
}
