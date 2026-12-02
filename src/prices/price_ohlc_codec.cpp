#include "price_ohlc_codec.h"

#include "price_history_batch_codec.h"
#include "proto_wire.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace fortis::prices::ohlc {
namespace {
constexpr int64_t kMaxExactInteger = 9007199254740991LL;

bool timestamp_iso_ms(int64_t milliseconds, char output[32]) {
  if (milliseconds < 0) return false;
  const int64_t seconds = milliseconds / 1000;
  const int millis = static_cast<int>(milliseconds % 1000);
  const time_t value = static_cast<time_t>(seconds); struct tm utc{};
  if (!gmtime_r(&value, &utc)) return false;
  char base[24]{};
  if (!strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &utc)) return false;
  return snprintf(output, 32, "%s.%03dZ", base, millis) > 0;
}

}  // namespace

// The OHLC JSON body: JSON.stringify({points, cache}) of the TypeScript
// result. `timestamp_ms` < 0 writes "timestamp":null.
bool EncodeJson(std::span<const PriceSeriesCandle> candles, bool cache_hit, int64_t timestamp_ms,
                std::span<char> output, size_t& length) {
  length = 0;
  if (output.empty()) return false;
  namespace wire = codec::history_batch;
  wire::OutBuffer writer{reinterpret_cast<uint8_t*>(output.data()), output.size() - 1};
  writer.Text("{\"points\":[");
  for (size_t i = 0; i < candles.size(); ++i) {
    const auto& candle = candles[i];
    if (i) writer.Text(",");
    writer.Byte('[');
    wire::AppendInteger(writer, candle.ts);
    writer.Byte(',');
    wire::AppendNumber(writer, candle.open);
    writer.Byte(',');
    wire::AppendNumber(writer, candle.high);
    writer.Byte(',');
    wire::AppendNumber(writer, candle.low);
    writer.Byte(',');
    wire::AppendNumber(writer, candle.close);
    writer.Byte(']');
  }
  writer.Text("],\"cache\":{\"hit\":"); writer.Text(cache_hit ? "true" : "false");
  writer.Text(",\"timestamp\":");
  if (timestamp_ms >= 0) {
    char timestamp[32]{};
    if (!timestamp_iso_ms(timestamp_ms, timestamp)) return false;
    wire::AppendJsonString(writer, timestamp, strlen(timestamp));
  } else {
    writer.Text("null");
  }
  writer.Text("}}");
  if (!writer.ok) return false;
  output[writer.used] = '\0';
  length = writer.used;
  return true;
}

// The OHLC protobuf body: toBinary(OhlcResponse) as protobuf-es writes it.
// proto3 implicit fields at their default (unix_millis 0, a +0 price,
// cache.hit false) are omitted; every point and the cache message are
// always present. `timestamp_ms` < 0 leaves cache.timestamp unset.
bool EncodeProto(std::span<const PriceSeriesCandle> candles, bool cache_hit, int64_t timestamp_ms,
                 std::span<uint8_t> output, size_t& length) {
  namespace pw = fortis::codec::proto_wire;
  length = 0;
  pw::Span body{output.data(), output.size()};
  for (const auto& candle : candles) {
    uint8_t point_bytes[64]{};
    pw::Span point{point_bytes, sizeof(point_bytes)};
    // The schema and Flutter chart consumer expect Unix epoch milliseconds.
    if (candle.ts) pw::PutVarintField(point, 1, static_cast<uint64_t>(candle.ts));
    pw::PutImplicitDouble(point, 2, candle.open);
    pw::PutImplicitDouble(point, 3, candle.high);
    pw::PutImplicitDouble(point, 4, candle.low);
    pw::PutImplicitDouble(point, 5, candle.close);
    pw::PutBytes(body, 1, point.data, point.used);
    if (!point.ok || !body.ok) return false;
  }
  uint8_t cache_bytes[64]{};
  pw::Span cache{cache_bytes, sizeof(cache_bytes)};
  if (cache_hit) pw::PutVarintField(cache, 1, 1);
  if (timestamp_ms >= 0) {
    char timestamp[32]{};
    if (!timestamp_iso_ms(timestamp_ms, timestamp)) return false;
    pw::PutBytes(cache, 2, timestamp, strlen(timestamp));
  }
  pw::PutBytes(body, 2, cache.data, cache.used);
  if (!cache.ok || !body.ok) return false;
  length = body.used;
  return true;
}

// Rows must be exactly five JSON numbers with a safe non-negative integer
// timestamp, at most kProviderMaxPoints of them, in a body the bounded
// parser accepts (256 KiB, 8,192 tokens). Rows keep the provider's order.
ProviderBody ParseProvider(std::span<const uint8_t> body, std::span<PriceSeriesCandle> output,
                           std::span<codec::BoundedJsonToken> tokens, size_t& count) {
  codec::BoundedJsonDocument document;
  codec::BoundedJsonError error{};
  count = 0;
  if (!body.data()) return ProviderBody::kRefused;
  if (!document.Parse(body.data(), body.size(), tokens.data(), tokens.size(), &error))
    return error == codec::BoundedJsonError::kInvalidInput ? ProviderBody::kUnparseable
                                                    : ProviderBody::kRefused;
  const codec::BoundedJsonToken* root = document.token(document.root());
  if (!root) return ProviderBody::kRefused;
  if (root->type != codec::BoundedJsonType::kArray) return ProviderBody::kNotArray;
  size_t rows = 0;
  for (uint32_t row = root->first_child; row != codec::kBoundedJsonNoToken;
       row = document.token(row)->next_sibling) {
    if (rows >= output.size() || rows >= kProviderMaxPoints) return ProviderBody::kRefused;
    const codec::BoundedJsonToken* tuple = document.token(row);
    if (!tuple || tuple->type != codec::BoundedJsonType::kArray) return ProviderBody::kRefused;
    double values[5]{}; size_t field = 0;
    for (uint32_t item = tuple->first_child; item != codec::kBoundedJsonNoToken;
         item = document.token(item)->next_sibling) {
      if (field >= 5 || !document.Number(item, &values[field])) return ProviderBody::kRefused;
      ++field;
    }
    if (field != 5 || values[0] < 0 || values[0] > kMaxExactInteger ||
        floor(values[0]) != values[0]) return ProviderBody::kRefused;
    output[rows] = fortis::prices::PriceSeriesCandle{};
    output[rows].ts = static_cast<int64_t>(values[0]);
    output[rows].open = values[1]; output[rows].high = values[2];
    output[rows].low = values[3]; output[rows].close = values[4];
    ++rows;
  }
  count = rows;
  return ProviderBody::kRows;
}

}  // namespace fortis::prices::ohlc
