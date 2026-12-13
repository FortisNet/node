#pragma once
#include <openssl/ssl.h>
#include <cstring>
#include <string_view>

namespace vpn::fortiswire {
// One explicit application protocol. Retain the TLS library's ALPN framing.
inline constexpr unsigned char offer[] =
    "\x0c"
    "fortiswire/1";
inline constexpr std::string_view protocol{"fortiswire/1"};
static_assert(offer[0] == protocol.size() && sizeof(offer) == protocol.size() + 2);
inline int select(SSL*, const unsigned char** out, unsigned char* length, const unsigned char* in, unsigned int size,
                  void*) {
  // Lab v1 deliberately permits a single offer only.
  if (size != sizeof(offer) - 1 || std::memcmp(in, offer, size) != 0) return SSL_TLSEXT_ERR_ALERT_FATAL;
  *out = offer + 1;
  *length = offer[0];
  return SSL_TLSEXT_ERR_OK;
}
inline bool configure(SSL_CTX* ctx) {
  SSL_CTX_set_alpn_select_cb(ctx, select, nullptr);
  return SSL_CTX_set_alpn_protos(ctx, offer, sizeof(offer) - 1) == 0;
}
inline bool negotiated(const SSL* ssl) {
  const unsigned char* data = nullptr;
  unsigned int n = 0;
  SSL_get0_alpn_selected(ssl, &data, &n);
  return n == protocol.size() && data && std::memcmp(data, protocol.data(), n) == 0;
}
}  // namespace vpn::fortiswire
