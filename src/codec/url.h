#pragma once

#include <stddef.h>
#include <stdint.h>

// The node's URL parser. It decides which addresses the node may fetch and
// which provider links reach a client, and it builds the canonical article
// URL that is part of a stored news key.
//
// Accepted syntax: the WHATWG URL Standard (https://url.spec.whatwg.org/),
// "basic URL parser" with an optional base URL, with these rules of the
// node's own:
//   - No internationalised domain names. The host of a URL must be ASCII:
//     a host that contains a non-ASCII character, a percent-encoded
//     non-ASCII byte (`%80` to `%FF`), or a label that starts with `xn--`
//     in any letter case is REFUSED, for every scheme. The node has no IDNA
//     mapping, normalisation or punycode: refusing is always safe, guessing
//     the resolved name is not (docs/compat-decisions.md#idna). An ASCII
//     domain is lower-cased; percent-encoded ASCII in it is decoded first
//     and judged decoded (`%78n--a.example` is refused).
//   - IPv4 hosts in every number form the Standard reads (`0x7f.1`,
//     `2130706433`, octal) are normalised to dotted decimal, IPv6 hosts to
//     their compressed form, and default ports are dropped, so a caller
//     judges the address that would be dialled.
//   - Bounds: an input longer than kMaxInputBytes, or a URL whose
//     serialisation does not fit kMaxHrefBytes, is refused.
//   - Input that is not valid UTF-8 has each invalid sequence replaced with
//     U+FFFD before parsing (outside the host it is then percent-encoded;
//     in a host it is refused like any non-ASCII character).
//
// Security-relevant (docs/compat-decisions.md#whatwg-url): the parsed scheme,
// host type, host and port decide which feed, image and redirect targets the
// server may dial and which provider links reach the app. Never replace a
// call with ad-hoc string checks: IPv4 number forms and percent-encoded
// hosts must be normalised before they are judged.
//
// Ownership: every byte of working memory is the caller's UrlScratch and the
// caller's Url; nothing is allocated or retained. Failure: every function
// returns false (or an empty View) and never a partly parsed URL. No C++
// standard library; guest-safe; thread-safe as long as each thread uses its
// own scratch.
namespace fortis::codec::url {

// Inputs longer than this are refused.
constexpr size_t kMaxInputBytes = 8192;
// Serialized href capacity. A URL whose serialization does not fit is refused.
constexpr size_t kMaxHrefBytes = 16384;
constexpr uint32_t kOmitted = UINT32_MAX;

enum class HostType : uint8_t { kNone, kEmpty, kDomain, kIpv4, kIpv6, kOpaque };

// One parsed URL: the href serialization plus component offsets into it.
struct Url {
  char href[kMaxHrefBytes];
  size_t href_length = 0;       // href[href_length] == '\0'
  uint32_t protocol_end = 0;    // href[0, protocol_end) is e.g. "https:"
  uint32_t username_end = 0;
  uint32_t host_start = 0;
  uint32_t host_end = 0;
  int32_t port = -1;            // -1 when absent; default ports are elided
  uint32_t pathname_start = 0;
  uint32_t search_start = kOmitted;  // offset of '?', or kOmitted
  uint32_t hash_start = kOmitted;    // offset of '#', or kOmitted
  HostType host_type = HostType::kNone;
  bool special = false;
  // Internal parser state carried so a Url can serve as a base or be edited.
  uint8_t scheme_type_ = 1;  // the parser's scheme class (1 = not special)
  bool has_opaque_path_ = false;
};

// Working memory for one Parse/DomainToAscii/CanonicalArticleUrl call (the
// cleaned input, percent-coding, host, path and setter state, and the URL
// CanonicalArticleUrl edits): about 150 KiB. Callers own it; one scratch must
// not be used by two threads at once.
struct UrlScratch {
  char input[3 * kMaxInputBytes];  // cleaned input after U+FFFD replacement
  char path[kMaxHrefBytes];        // pathname being rebuilt; host copies
  char host[kMaxHrefBytes];        // percent-decoded host / encoded pieces
  char ascii[kMaxHrefBytes];       // lower-cased ASCII host; query serializing
  char other[kMaxHrefBytes];       // aliasing copies inside buffer edits
  char setter[kMaxHrefBytes];      // setter input (host, previous host)
  char params[kMaxHrefBytes];      // query parameter decode/serialize
  Url canonical;                   // the URL CanonicalArticleUrl edits
};

struct View {
  const char* data = nullptr;
  size_t length = 0;
};

// Parses `input` (against `base` when it is not null) into `out`; true when
// it is a URL by the rules above. `input` is UTF-8; invalid UTF-8 sequences
// are first replaced with U+FFFD (callers holding UTF-16 with lone
// surrogates must replace those with U+FFFD before encoding). `out` may not
// alias `base`.
bool Parse(const char* input, size_t length, const Url* base, Url* out,
           UrlScratch* scratch);

// The components, as the Standard's URL API names and serializes them. The
// views point into `url` and live as long as it does.
View Href(const Url& url);
View Protocol(const Url& url);  // "https:"
View Username(const Url& url);
View Password(const Url& url);
View Hostname(const Url& url);  // the host; IPv6 keeps its brackets
View Host(const Url& url);      // hostname[:port]
View Port(const Url& url);      // "" or the digits
View Pathname(const Url& url);
View Search(const Url& url);    // "" or "?…" ("" for a lone "?")
View Hash(const Url& url);      // "" or "#…" ("" for a lone "#")

// The node's "domain to ASCII" step for the host of a special URL (http,
// https, ws, wss, ftp, file): percent-decoding, then the ASCII-only rule
// above (non-ASCII and `xn--` labels refused), ASCII lower-casing and the
// Standard's forbidden domain code point check. Writes the ASCII host (not
// NUL-terminated) and its length; false when the host is refused, is empty
// or does not fit `capacity`. IPv4 detection is not applied here.
bool DomainToAscii(const char* utf8, size_t length, char* output, size_t capacity,
                   size_t* output_length, UrlScratch* scratch);

// The canonical form of an article URL, which is part of the stored key of
// an article without a guid, so its text for a given input must not change:
//   the fragment is dropped; the scheme is set to https; the host is
//   lower-cased and one leading "www." is removed; every query parameter
//   whose name matches /^(?:utm_|ref$|source$|fbclid$|gclid$|mc_)/i is
//   deleted; the result is the host, the path without trailing slashes,
//   and "?" plus the remaining parameters (form-urlencoded) when any remain.
// False when Parse refuses the input (the caller then falls back to the
// trimmed, ASCII lower-cased text itself) or the output does not fit.
bool CanonicalArticleUrl(const char* utf8, size_t length, char* output, size_t capacity,
                         size_t* output_length, UrlScratch* scratch);

}  // namespace fortis::codec::url
