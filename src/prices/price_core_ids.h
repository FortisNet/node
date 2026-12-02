#pragma once

#include "coin_id_registry.h"

namespace fortis::prices {
// Native wallet coverage only. No address or device-specific membership.
inline constexpr size_t kPriceCoreCount = [] {
  size_t count = 0;
  for (const auto& coin : providers::kCoinIdRegistry) count += coin.core;
  return count;
}();
inline constexpr auto kPriceCoreIds = [] {
  std::array<const char*, kPriceCoreCount> ids{};
  size_t index = 0;
  for (const auto& coin : providers::kCoinIdRegistry)
    if (coin.core) ids[index++] = coin.id;
  return ids;
}();
}  // namespace fortis::prices
