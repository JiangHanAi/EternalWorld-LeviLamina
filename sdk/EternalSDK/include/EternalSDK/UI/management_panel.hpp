#pragma once
#include <cstddef>
#include <cstdint>

namespace eternal::management::panel_contract {
inline constexpr std::uint32_t version=5;
inline constexpr std::uint32_t canAcknowledge=1u;
inline constexpr std::uint32_t canAppeal=2u;
inline constexpr std::uint32_t canReviewRequest=4u;
inline constexpr std::uint32_t canReviewWarning=8u;
inline constexpr std::uint32_t canWithdrawOwnRequest=16u;
inline constexpr std::uint32_t personalActions=canAcknowledge|canAppeal;
inline constexpr std::uint32_t reviewActions=canReviewRequest|canReviewWarning;
inline constexpr std::uint32_t allActions=personalActions|reviewActions|canWithdrawOwnRequest;
inline constexpr std::size_t reviewCodeLength=16u;
inline constexpr std::size_t targetCheckLength=6u;
inline constexpr std::size_t reasonMaxBytes=256u;
}
