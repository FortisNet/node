#include "ownership.h"
#include "market_view.h"

#include "ascii_case.h"
#include "date_parse.h"
#include "threading.h"
#include "url.h"

#include <math.h>
#include <mbedtls/sha256.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

namespace fortis::discovery::market_view {
namespace {

using codec::history_batch::AppendNumber;
using codec::history_batch::AppendJsonString;

const codec::BoundedJsonToken* field(const codec::BoundedJsonDocument& document, uint32_t row,
                              const char* name, uint32_t* index) {
  *index = document.FindObjectValue(row, name);
  return *index == codec::kBoundedJsonNoToken ? nullptr : document.token(*index);
}

// num(): a finite JSON number, else null.
bool number(const codec::BoundedJsonDocument& document, uint32_t row, const char* name,
            double* value) {
  uint32_t index = 0;
  const codec::BoundedJsonToken* item = field(document, row, name, &index);
  return item && item->type == codec::BoundedJsonType::kNumber && document.Number(index, value);
}

void append_number(OutBuffer& out, const codec::BoundedJsonDocument& document, uint32_t row,
                   const char* name) {
  double value = 0;
  if (number(document, row, name, &value)) AppendNumber(out, value);
  else out.Text("null");
}

// A decoded string field into the caller's scratch; false when absent, not a
// string or empty (str()).
bool string_field(const codec::BoundedJsonDocument& document, uint32_t row, const char* name,
                  char* scratch, size_t capacity, size_t* length) {
  uint32_t index = 0;
  const codec::BoundedJsonToken* item = field(document, row, name, &index);
  if (!item || item->type != codec::BoundedJsonType::kString) return false;
  if (!document.DecodeString(index, scratch, capacity, length)) return false;
  return *length > 0;
}

}  // namespace

bool AppendMarketEntry(const codec::BoundedJsonDocument& document, uint32_t row, const char* id,
                       size_t id_length, const char* logo_key, OutBuffer& out,
                       MarketViewScratch* buffers) {
  const codec::BoundedJsonToken* object = document.token(row);
  if (!object || object->type != codec::BoundedJsonType::kObject || !buffers) return false;
  char* scratch = buffers->text;
  char* upper = buffers->upper;
  size_t length = 0;
  out.Text("{\"id\":");
  AppendJsonString(out, id, id_length);
  out.Text(",\"symbol\":");
  if (string_field(document, row, "symbol", scratch, sizeof(buffers->text), &length)) {
    size_t mapped = 0;
    // Display text: upper-cased in ASCII only, so "ß" stays "ß"
    // (compat-decisions.md#js-case).
    if (!codec::AsciiToUpperCase(scratch, length, upper, sizeof(buffers->upper), &mapped)) return false;
    AppendJsonString(out, upper, mapped);
  } else {
    out.Text("null");
  }
  out.Text(",\"name\":");
  if (string_field(document, row, "name", scratch, sizeof(buffers->text), &length))
    AppendJsonString(out, scratch, length);
  else out.Text("null");
  struct Numeric { const char* key; const char* source; };
  static constexpr Numeric kLeading[] = {
    {"priceUsd", "current_price"},
    {"change1hPct", "price_change_percentage_1h_in_currency"},
    {"change24hPct", "price_change_percentage_24h"},
    {"change7dPct", "price_change_percentage_7d_in_currency"},
    {"change14dPct", "price_change_percentage_14d_in_currency"},
    {"change30dPct", "price_change_percentage_30d_in_currency"},
    {"change200dPct", "price_change_percentage_200d_in_currency"},
    {"change1yPct", "price_change_percentage_1y_in_currency"},
    {"marketCapUsd", "market_cap"},
  };
  for (const Numeric& item : kLeading) {
    out.Byte(','); out.Byte('"'); out.Text(item.key); out.Text("\":");
    append_number(out, document, row, item.source);
  }
  // int(): Math.trunc of a finite number (-0.5 truncates to -0, written 0).
  out.Text(",\"marketCapRank\":");
  double rank = 0;
  if (number(document, row, "market_cap_rank", &rank)) AppendNumber(out, trunc(rank));
  else out.Text("null");
  static constexpr Numeric kTrailing[] = {
    {"fdvUsd", "fully_diluted_valuation"},
    {"volume24hUsd", "total_volume"},
    {"high24hUsd", "high_24h"},
    {"low24hUsd", "low_24h"},
    {"circulatingSupply", "circulating_supply"},
    {"totalSupply", "total_supply"},
    {"maxSupply", "max_supply"},
    {"athUsd", "ath"},
  };
  for (const Numeric& item : kTrailing) {
    out.Byte(','); out.Byte('"'); out.Text(item.key); out.Text("\":");
    append_number(out, document, row, item.source);
  }
  auto iso = [&](const char* key, const char* source) {
    out.Byte(','); out.Byte('"'); out.Text(key); out.Text("\":");
    if (string_field(document, row, source, scratch, sizeof(buffers->text), &length) &&
        DateParseValid(scratch, length))
      AppendJsonString(out, scratch, length);
    else
      out.Text("null");
  };
  iso("athAt", "ath_date");
  out.Text(",\"athChangePct\":");
  append_number(out, document, row, "ath_change_percentage");
  out.Text(",\"atlUsd\":");
  append_number(out, document, row, "atl");
  iso("atlAt", "atl_date");
  out.Text(",\"atlChangePct\":");
  append_number(out, document, row, "atl_change_percentage");
  // sparkline(): an object's `price` member, or the value itself; finite
  // numbers only, the newest kSparklineCap kept.
  out.Text(",\"sparkline7d\":[");
  uint32_t index = 0;
  const codec::BoundedJsonToken* raw = field(document, row, "sparkline_in_7d", &index);
  if (raw && raw->type == codec::BoundedJsonType::kObject) {
    index = document.FindObjectValue(index, "price");
    raw = index == codec::kBoundedJsonNoToken ? nullptr : document.token(index);
  }
  if (raw && raw->type == codec::BoundedJsonType::kArray) {
    size_t finite = 0;
    for (uint32_t child = raw->first_child; child != codec::kBoundedJsonNoToken;
         child = document.token(child)->next_sibling)
      if (document.token(child)->type == codec::BoundedJsonType::kNumber) ++finite;
    size_t skip = finite > kSparklineCap ? finite - kSparklineCap : 0;
    bool first = true;
    for (uint32_t child = raw->first_child; child != codec::kBoundedJsonNoToken;
         child = document.token(child)->next_sibling) {
      double value = 0;
      if (document.token(child)->type != codec::BoundedJsonType::kNumber ||
          !document.Number(child, &value)) continue;
      if (skip) { --skip; continue; }
      if (!first) out.Byte(',');
      first = false;
      AppendNumber(out, value);
    }
  }
  out.Text("],\"logoMediaKey\":");
  if (logo_key) { out.Byte('"'); out.Text(logo_key); out.Byte('"'); }
  else out.Text("null");
  out.Byte('}');
  return out.ok;
}

bool RowImage(const codec::BoundedJsonDocument& document, uint32_t row, char* output, size_t capacity,
              size_t* length) {
  uint32_t index = 0;
  const codec::BoundedJsonToken* item = field(document, row, "image", &index);
  return item && item->type == codec::BoundedJsonType::kString &&
         document.DecodeString(index, output, capacity, length);
}

bool DateParseValid(const char* text, size_t length) {
  double ignored = 0;
  return codec::ParseDate(text, length, &ignored);
}

namespace {

// One parser workspace (about 220 KiB) shared by every IsHttpUrl caller and
// allocated on first use, so callers on different threads serialize here
// instead of sharing unguarded static buffers.
fortis::base::Mutex g_url_mutex;
struct UrlWorkspace {
  fortis::codec::url::Url url;
  fortis::codec::url::UrlScratch scratch;
};
std::unique_ptr<UrlWorkspace, base::StorageDeleter> g_url_workspace;

}  // namespace

bool IsHttpUrl(const char* raw, size_t raw_length) {
  fortis::base::LockGuard g_url_lock(g_url_mutex);
  if (!g_url_workspace) g_url_workspace = base::AllocateStorage<UrlWorkspace>(sizeof(UrlWorkspace));
  bool http = false;
  if (g_url_workspace && fortis::codec::url::Parse(raw, raw_length, nullptr, &g_url_workspace->url,
                                            &g_url_workspace->scratch)) {
    const fortis::codec::url::View protocol = fortis::codec::url::Protocol(g_url_workspace->url);
    http = (protocol.length == 5 && memcmp(protocol.data, "http:", 5) == 0) ||
           (protocol.length == 6 && memcmp(protocol.data, "https:", 6) == 0);
  }
  return http;
}

void MediaKeyFor(const char* url, size_t length, char output[kMediaKeyChars + 1]) {
  unsigned char digest[32];
  mbedtls_sha256(reinterpret_cast<const unsigned char*>(url), length, digest, 0);
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < kMediaKeyChars / 2; ++i) {
    output[i * 2] = kHex[digest[i] >> 4];
    output[i * 2 + 1] = kHex[digest[i] & 15];
  }
  output[kMediaKeyChars] = '\0';
}

}  // namespace fortis::discovery::market_view
