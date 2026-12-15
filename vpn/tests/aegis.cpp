#include "session.hpp"
#include <cstdio>
#include <vector>

using namespace vpn;
using namespace vpn::lab;
using namespace vpn::lab::experimental;
using Wire = std::vector<Byte>;

static Wire capture(Pair& pair, Bytes data) {
  require(pair.client.write(data) && pair.link.b.readable(500), "send");
  Wire raw(1600);
  auto n = recv(pair.link.b.fd(), raw.data(), raw.size(), 0);
  require(n == ssize_t(data.size()+21) && raw.front() == Records::marker, "record format");
  raw.resize(n);
  return raw;
}

int main() {
  static_assert(eligible({true, false, true}) && !eligible({false, true, true}) &&
                !eligible({true, true, false}));
  for (bool known : {false, true})
    for (bool aes : {false, true})
      for (bool multiply : {false, true})
        for (bool available : {false, true}) {
          const GcmHardware hw{aes, multiply, known};
          require(should_offer(device_suites(hw), hw, available) == (known && aes && available),
                  "AEGIS preference must not depend on GHASH acceleration");
          for (Suite fixed : {Suite::chacha, Suite::aes128, Suite::aes256})
            require(!should_offer(fixed, hw, available), "fixed cipher must never offer AEGIS");
        }
  int alert = 0;
  constexpr Byte unknown[] = {'F','W','L',2};
  require(experimental::parse(nullptr, extension, 0, unknown, sizeof unknown, nullptr, 0, &alert, nullptr) == 0 &&
          alert == SSL_AD_ILLEGAL_PARAMETER, "reject unsupported lab version");
  Credentials client("client", device_suites()), server("server", device_suites());
  bool isolated = false;
  try {
    Socket unconnected;
    Endpoint rejected(client, unconnected, false);
  } catch (const std::runtime_error& e) {
    isolated = std::string_view(e.what()) == "loopback required";
  }
  require(isolated, "connected loopback required before negotiation");
  Credentials oldClient("client", Suite::chacha), oldServer("server", Suite::chacha);
  std::array<Byte, 16384> scratch{};
  Wire payload(max_plain, 0x5a);
  for (bool legacy_client : {true, false}) {
    Pair mixed(legacy_client ? oldClient : client, legacy_client ? server : oldServer);
#ifdef FW_REQUIRE_AEGIS
    require(!mixed.establish() && !mixed.client.ready() && !mixed.server.ready(),
            "strict mode refuses missing echo or offer");
#else
    require(mixed.establish() && mixed.server.data_suite() == name(Suite::chacha) &&
            mixed.client.data_suite() == name(Suite::chacha) && mixed.client.write(payload) &&
            mixed.link.b.readable(500) && std::ranges::equal(mixed.server.read(scratch), payload),
            "legacy interoperability");
#endif
  }
  if (device_suites() == Suite::aes_preferred) {
    Credentials fixed("server", Suite::aes128);
    Pair legacy(client, fixed);
#ifdef FW_REQUIRE_AEGIS
    require(!legacy.establish(), "no silent AES fallback");
#else
    require(legacy.establish() && legacy.client.data_suite() == name(Suite::aes128) &&
            legacy.server.data_suite() == name(Suite::aes128) && legacy.server.write(payload) &&
            legacy.link.a.readable(500) && std::ranges::equal(legacy.client.read(scratch), payload),
            "legacy AES-GCM interoperability");
#endif
  }
  Pair pair(client, server);
#ifdef FW_REQUIRE_AEGIS
  if (!hardware_available()) {
    require(!pair.establish(), "strict hardware gate");
    puts("Strict AEGIS refused unsupported hardware");
    return 0;
  }
  puts("Strict AEGIS rejected legacy peers");
#endif
  require(pair.establish(), "handshake");
  if (!hardware_available()) {
    require(pair.client.data_suite() == pair.client.negotiated_suite(), "no hardware");
    puts("DTLS fallback passed. AEGIS hardware unavailable.");
    return 0;
  }
  require(pair.client.data_suite() == data_cipher && pair.server.data_suite() == data_cipher, "AEGIS default");
  auto deliver = [&](const Wire& raw, bool accept) {
    require(send(pair.link.a.fd(), raw.data(), raw.size(), 0) == ssize_t(raw.size()) &&
            pair.link.b.readable(500), "inject");
    auto result = pair.server.read(scratch);
    require(accept ? std::ranges::equal(result, payload) : result.empty(), "authentication or replay");
  };
  auto first = capture(pair, payload), second = capture(pair, payload);
  for (size_t i : {size_t(2), size_t(5), first.size()-1}) {
    auto altered = first;
    altered[i] ^= 1;
    deliver(altered, false);
  }
  auto truncated = first;
  truncated.pop_back();
  deliver(truncated, false);
  auto oversized = first;
  oversized.push_back(0);
  deliver(oversized, false);
  deliver(second, true);
  deliver(first, true);
  const auto remaining = pair.client.writes_left();
  require(pair.client.step() && pair.server.step() && pair.client.writes_left() == remaining,
          "repeated admission preserves counters");
  deliver(first, false);
  auto delayed = capture(pair, payload);
  for (int i=0; i<64; ++i) deliver(capture(pair, payload), true);
  deliver(delayed, false);
  require(send(pair.link.b.fd(), first.data(), first.size(), 0) == ssize_t(first.size()) &&
          pair.link.a.readable(500) && pair.client.read(scratch).empty(), "direction isolation");
  require(pair.server.write(payload) && pair.link.a.readable(500) &&
          std::ranges::equal(pair.client.read(scratch), payload), "reverse");
  Pair replacement(client, server);
  require(replacement.establish() && replacement.client.data_suite() == data_cipher, "fresh session");
  require(send(replacement.link.a.fd(), first.data(), first.size(), 0) == ssize_t(first.size()) &&
          replacement.link.b.readable(500) && replacement.server.read(scratch).empty(), "key separation");
  require(replacement.client.write(payload) && replacement.link.b.readable(500) &&
          std::ranges::equal(replacement.server.read(scratch), payload), "fresh counter zero");
  replacement.client.retire();
  require(!replacement.client.step() && !replacement.client.write(payload), "no retired endpoint reuse");
  puts("AEGIS-128L default, fallback, full MTU, direction, tamper, reorder, replay and rekey passed");
}
