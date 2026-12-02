#pragma once

#include <array>
#include <string_view>

namespace fortis::providers {

// FortisNet owns these stable IDs. Existing mobile IDs are the initial
// public spellings. Provider request and response identifiers are explicit.
struct CoinIdentity {
  const char* id;
  const char* coingecko_id;
  const char* kraken_usd_pair;
  const char* kraken_result_key;
  bool core;
  bool legacy_kraken_fallback = false;
};

inline constexpr CoinIdentity kCoinIdRegistry[] = {
    {"bitcoin", "bitcoin", "XBTUSD", "XXBTZUSD", true},
    {"ethereum", "ethereum", "ETHUSD", "XETHZUSD", true},
    {"binancecoin", "binancecoin", "BNBUSD", "BNBUSD", true},
    {"ripple", "ripple", "XRPUSD", "XXRPZUSD", true},
    {"solana", "solana", "SOLUSD", "SOLUSD", true},
    {"algorand", "algorand", "ALGOUSD", "ALGOUSD", true},
    {"tron", "tron", "TRXUSD", "TRXUSD", false, true},
    {"avalanche-2", "avalanche-2", "AVAXUSD", "AVAXUSD", false, true},
    {"the-open-network", "the-open-network", "TONUSD", "TONUSD", false, true},
    {"dogecoin", "dogecoin", "DOGEUSD", "XDGUSD", false},
    {"cardano", "cardano", "ADAUSD", "ADAUSD", false},
    {"polkadot", "polkadot", "DOTUSD", "DOTUSD", false},
    {"chainlink", "chainlink", "LINKUSD", "LINKUSD", false},
    {"litecoin", "litecoin", "LTCUSD", "XLTCZUSD", false},
    {"bitcoin-cash", "bitcoin-cash", "BCHUSD", "BCHUSD", false},
    {"stellar", "stellar", "XLMUSD", "XXLMZUSD", false},
};

constexpr const CoinIdentity* FindCoinIdentity(std::string_view id) {
  for (const auto& coin : kCoinIdRegistry)
    if (id == coin.id) return &coin;
  return nullptr;
}

constexpr const char* CoinGeckoIdForCoin(const char* id) {
  const auto* coin = FindCoinIdentity(id);
  return coin ? coin->coingecko_id : id;
}

static_assert([] {
  for (const auto& coin : kCoinIdRegistry) {
    for (const auto& other : kCoinIdRegistry) {
      if (&coin != &other &&
          (std::string_view(coin.id) == other.id || std::string_view(coin.coingecko_id) == other.coingecko_id ||
           std::string_view(coin.kraken_result_key) == other.kraken_result_key))
        return false;
    }
  }
  return true;
}());

}  // namespace fortis::providers
