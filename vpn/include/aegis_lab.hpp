#pragma once
// Private test transport, separate from the DTLS handshake cipher.
#if defined(FW_AEGIS_LONDON) && (!defined(FW_REQUIRE_AEGIS) || defined(FW_AEGIS_LOOPBACK))
#error "Direct staging requires strict mode and a separate binary"
#elif !defined(FW_AEGIS_LONDON) && !defined(FW_AEGIS_LOOPBACK)
#error "AEGIS records require an isolated test target"
#endif
#include "cipher_policy.hpp"
#include "fortiswire.hpp"
#include "loopback.hpp"
#include "record.hpp"
#include <aegis.h>
#include <openssl/ssl.h>

namespace vpn::lab::experimental {
inline constexpr std::string_view data_cipher = "AEGIS-128L";
inline constexpr bool eligible(GcmHardware hw) { return hw.known && hw.aes; }

inline constexpr bool should_offer(Suite suite, GcmHardware hw, bool backend_available) {
  return backend_available && eligible(hw) && suite == device_suites(hw);
}

inline bool hardware_available() {
  if (!eligible(detect_gcm_hardware())) return false;
#if defined(__x86_64__) || defined(__i386__)
  // The pinned libaegis AES-NI implementation also requires OS-enabled AVX.
  return __builtin_cpu_supports("avx");
#else
  return true;
#endif
}

// Private-use extension. The server echoes only a supported ClientHello offer.
// Both messages are covered by Finished. No post-handshake capability messages.
inline constexpr unsigned extension = 0xff71;
inline constexpr Byte offer_bytes[] = {'F','W','L',1};
inline int index() {
  static const int slot = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
  return slot;
}
inline bool selected(const SSL* ssl) {
  return index() >= 0 && SSL_get_ex_data(ssl, index()) != nullptr;
}
inline int add(SSL* ssl, unsigned, unsigned, const Byte** out, size_t* size, X509*, size_t, int*, void*) {
  if (SSL_is_server(ssl) && !selected(ssl)) return 0;
  *out = offer_bytes;
  *size = sizeof offer_bytes;
  return 1;
}
inline int parse(SSL* ssl, unsigned, unsigned, const Byte* in, size_t size, X509*, size_t, int* alert, void*) {
  if (size != sizeof offer_bytes || std::memcmp(in, offer_bytes, size) != 0) {
    *alert = SSL_AD_ILLEGAL_PARAMETER;
    return 0;
  }
  return SSL_set_ex_data(ssl, index(), ssl);
}
// draft-irtf-cfrg-aegis-aead-15, Appendix A.2.2. Check the selected
// implementation once, including on cross-compiled Android test builds.
inline bool self_test() {
  constexpr Byte key[16]{0x10, 1}, iv[16]{0x10, 0, 2}, plain[16]{};
  constexpr Byte expected[32]{
    0xc1,0xc0,0xe5,0x8b,0xd9,0x13,0x00,0x6f,0xeb,0xa0,0x0f,0x4b,0x3c,0xc3,0x59,0x4e,
    0xab,0xe0,0xec,0xe8,0x0c,0x24,0x86,0x8a,0x22,0x6a,0x35,0xd1,0x6b,0xda,0xe3,0x7a};
  Byte output[32], recovered[16];
  return aegis128l_encrypt_detached(output, output+16, 16, plain, 16, nullptr, 0, iv, key) == 0 &&
         std::memcmp(output, expected, 32) == 0 &&
         aegis128l_decrypt_detached(recovered, output, 16, output+16, 16, nullptr, 0, iv, key) == 0 &&
         std::memcmp(recovered, plain, 16) == 0;
}
inline void configure(SSL_CTX* ctx) {
  static const bool init = aegis_init() == 0 && self_test();
  require(init && index() >= 0 &&
          SSL_CTX_add_custom_ext(ctx, extension, SSL_EXT_CLIENT_HELLO | SSL_EXT_TLS1_2_SERVER_HELLO,
                                 add, nullptr, nullptr, parse, nullptr) == 1, "AEGIS lab extension");
}

class Records {
  static constexpr size_t header = 5, tag = 16;
  static constexpr uint32_t limit = 1u << 20;
  struct Direction { Byte key[16], nonce[16]; };
  struct Material { Direction client, server; } keys_{};
  static_assert(sizeof(Material) == 64);
  Direction *tx_ = nullptr, *rx_ = nullptr;
  uint32_t next_ = 0, highest_ = 0;
  uint64_t seen_ = 0;
  static void nonce(Direction& d, const Byte* prefix) {
    std::memcpy(d.nonce + 12, prefix + 1, 4);
  }

 public:
  static constexpr Byte marker = 0xe1;
  Records(const Records&) = delete;
  Records& operator=(const Records&) = delete;
  ~Records() { OPENSSL_cleanse(&keys_, sizeof keys_); }
  Records() = default;
  bool received() const { return seen_ != 0; }
  bool start(SSL* ssl, fortiswire::Profile profile) {
#ifdef FW_AEGIS_LONDON
    constexpr char label[] = "EXPORTER-FortisWire-London-test-AEGIS-128L-v1";
#else
    constexpr char label[] = "EXPORTER-FortisWire-loopback-AEGIS-128L-v1";
#endif
    const auto context = fortiswire::offer(profile);
    if (tx_ || !ssl || !SSL_is_init_finished(ssl) || SSL_get_verify_result(ssl) != X509_V_OK ||
        !SSL_get0_peer_certificate(ssl) || !fortiswire::negotiated(ssl, profile) ||
        !selected(ssl) || SSL_get_extms_support(ssl) != 1 || SSL_session_reused(ssl) ||
        SSL_export_keying_material(ssl, reinterpret_cast<Byte*>(&keys_), sizeof keys_,
          label, sizeof(label)-1, reinterpret_cast<const Byte*>(context.data()), context.size(), 1) != 1)
      return false;
    tx_ = &keys_.client;
    rx_ = &keys_.server;
    if (SSL_is_server(ssl)) std::swap(tx_, rx_);
    return true;
  }
#ifdef FW_KERNEL_GUEST_TEST
  // One-way transfer of a fresh loopback endpoint only. Never fork an epoch.
  bool handoff(int control, int udp, uint64_t deadline_ns, bool server) {
    if (tx_ != (server ? &keys_.server : &keys_.client) || next_ || seen_ || getpid() != 1) return false;
    struct { Material material; uint64_t deadline; int socket; uint32_t role; }
        request{{*tx_, *rx_}, deadline_ns, udp, server ? 1u : 0u};
    static_assert(sizeof(request) == 80);
    tx_ = rx_ = nullptr;
    OPENSSL_cleanse(&keys_, sizeof keys_);
    const auto n = ::write(control, &request, sizeof request);
    OPENSSL_cleanse(&request, sizeof request);
    return n == sizeof request;
  }
#endif
  bool write(int fd, Bytes plain) {
    if (!tx_ || next_ >= limit || plain.empty() || plain.size() > max_plain) return false;
    std::array<Byte, header + max_plain + tag> wire;
    wire[0] = marker;
    const uint32_t seq = htonl(next_++);
    std::memcpy(wire.data()+1, &seq, 4);
    nonce(*tx_, wire.data());
    auto* body = wire.data() + header;
    if (aegis128l_encrypt_detached(body, body + plain.size(), tag, plain.data(), plain.size(),
                                  wire.data(), header, tx_->nonce, tx_->key) != 0) return false;
    const size_t n = header + plain.size() + tag;
    return send(fd, wire.data(), n, 0) == ssize_t(n);
  }
  Bytes read(int fd, std::span<Byte, 16384> out) {
    if (!rx_) return {};
    // Extra byte makes truncated oversized datagrams distinguishable.
    std::array<Byte, header + max_plain + tag + 1> wire;
    const auto n = recv(fd, wire.data(), wire.size(), 0);
    if (n <= ssize_t(header + tag) || n >= ssize_t(wire.size()) || wire[0] != marker) return {};
    uint32_t seq;
    std::memcpy(&seq, wire.data()+1, 4);
    seq = ntohl(seq);
    if (seq >= limit) return {};
    if (seq <= highest_) {
      const auto age = highest_ - seq;
      if (age >= 64 || (seen_ & (uint64_t{1} << age))) return {};
    }
    nonce(*rx_, wire.data());
    const auto length = size_t(n) - header - tag;
    const auto* body = wire.data() + header;
    if (aegis128l_decrypt_detached(out.data(), body, length, body + length, tag,
                                  wire.data(), header, rx_->nonce, rx_->key) != 0) {
      OPENSSL_cleanse(out.data(), length);
      return {};
    }
    // Advance only on authenticated records, including after a large gap.
    if (seq > highest_) {
      const auto gap = seq - highest_;
      seen_ = gap >= 64 ? 0 : seen_ << gap;
      highest_ = seq;
    }
    seen_ |= uint64_t{1} << (highest_ - seq);
    return out.first(length);
  }
};
} // namespace vpn::lab::experimental
