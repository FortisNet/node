#pragma once
#include <openssl/ssl.h>
#include <cstring>
#include <string_view>

namespace vpn::fortiswire {
// One exact ALPN offer per connection, with no automatic profile fallback.
enum class Profile {
  supervised,
  point,
#ifndef FORTISWIRE_FIXED_PROFILES
  pool,
  internet,
  dual,
#endif
};
inline constexpr std::string_view supervised{"\x0c" "fortiswire/1"};
inline constexpr std::string_view point{"\x12" "fortiswire/point/1"};
inline constexpr std::string_view pool{"\x11" "fortiswire/pool/1"};
inline constexpr std::string_view internet{"\x11" "fortiswire/exit/1"};
inline constexpr std::string_view dual{"\x11" "fortiswire/exit/2"};
static_assert(dual[0] + 1u == dual.size());
static_assert(internet[0] + 1u == internet.size());
static_assert(pool[0] + 1u == pool.size());
static_assert(supervised[0] + 1u == supervised.size() && point[0] + 1u == point.size());
inline constexpr auto offer(Profile profile) {
#ifndef FORTISWIRE_FIXED_PROFILES
  if (profile == Profile::dual) return dual;
  if (profile == Profile::internet) return internet;
  if (profile == Profile::pool) return pool;
#endif
  return profile == Profile::point ? point : supervised;
}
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
  auto callback = profile == Profile::point ? select<Profile::point> : select<Profile::supervised>;
#ifndef FORTISWIRE_FIXED_PROFILES
  if (profile == Profile::dual) callback = select<Profile::dual>;
  if (profile == Profile::internet) callback = select<Profile::internet>;
  if (profile == Profile::pool) callback = select<Profile::pool>;
#endif
  SSL_CTX_set_alpn_select_cb(ctx, callback, nullptr);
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
