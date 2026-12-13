#pragma once
#include <openssl/ssl.h>
#include <cstring>
#include <string_view>

namespace vpn::fortiswire {
// One exact ALPN offer per connection, with no automatic profile fallback.
enum class Profile { supervised, point };
inline constexpr std::string_view supervised{"\x0c" "fortiswire/1"};
inline constexpr std::string_view point{"\x12" "fortiswire/point/1"};
static_assert(supervised[0] + 1u == supervised.size() && point[0] + 1u == point.size());
inline constexpr auto offer(Profile profile) { return profile == Profile::point ? point : supervised; }
template <Profile profile>
inline int select(SSL*, const unsigned char** out, unsigned char* length, const unsigned char* in, unsigned int size,
                  void*) {
  constexpr auto wire = offer(profile);
  if (size != wire.size() || std::memcmp(in, wire.data(), size) != 0) return SSL_TLSEXT_ERR_ALERT_FATAL;
  *out = reinterpret_cast<const unsigned char*>(wire.data() + 1);
  *length = wire.front();
  return SSL_TLSEXT_ERR_OK;
}
inline bool configure(SSL_CTX* ctx, Profile profile) {
  SSL_CTX_set_alpn_select_cb(ctx, profile == Profile::point ? select<Profile::point> : select<Profile::supervised>, nullptr);
  auto wire = offer(profile);
  return SSL_CTX_set_alpn_protos(ctx, reinterpret_cast<const unsigned char*>(wire.data()), wire.size()) == 0;
}
inline bool negotiated(const SSL* ssl, Profile profile) {
  const unsigned char* data = nullptr;
  unsigned int n = 0;
  SSL_get0_alpn_selected(ssl, &data, &n);
  auto expected = offer(profile).substr(1);
  return n == expected.size() && data && std::memcmp(data, expected.data(), n) == 0;
}
}  // namespace vpn::fortiswire
