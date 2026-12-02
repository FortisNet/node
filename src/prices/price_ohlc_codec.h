#pragma once

#include "bounded_json.h"
#include "price_series_store.h"

#include <span>

namespace fortis::prices::ohlc {

constexpr size_t kProviderMaxPoints = 400;

enum class ProviderBody : uint8_t {
  kRows,
  kNotArray,     // Valid JSON that the provider contract treats as an empty series.
  kUnparseable,  // Invalid JSON, eligible for a provider retry.
  kRefused,      // Input, schema, or capacity refusal.
};

/// Decodes provider rows in input order using caller-owned token scratch.
/// Only kRows publishes a nonzero count. Output rows may be modified on refusal.
ProviderBody ParseProvider(std::span<const uint8_t> body, std::span<PriceSeriesCandle> output,
                           std::span<codec::BoundedJsonToken> tokens, size_t& count);

/// Writes the wallet response into the caller's buffer. A negative timestamp
/// means absent. Failure leaves length zero. JSON requires room for a NUL.
bool EncodeJson(std::span<const PriceSeriesCandle> candles, bool cache_hit, int64_t timestamp_ms,
                std::span<char> output, size_t& length);
bool EncodeProto(std::span<const PriceSeriesCandle> candles, bool cache_hit, int64_t timestamp_ms,
                 std::span<uint8_t> output, size_t& length);

}  // namespace fortis::prices::ohlc
