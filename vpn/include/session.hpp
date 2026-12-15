#pragma once
#include "loopback.hpp"
#if defined(FW_REQUIRE_AEGIS) && !defined(FW_AEGIS_LOOPBACK) && !defined(FW_AEGIS_LONDON)
#error "Required AEGIS is limited to the isolated test target"
#endif
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
#include "aegis_lab.hpp"
#endif
#include "cipher_policy.hpp"
#include "fortiswire.hpp"
#include "record.hpp"
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <chrono>
#include <cerrno>
#include <memory>
#include <optional>
#include <string>

namespace vpn::lab {
inline void verify_peers(SSL_CTX* ctx, const std::string& role, const char* ca = "ca.pem", EVP_PKEY* supplied = nullptr) {
  require(SSL_CTX_load_verify_locations(ctx, ca, nullptr) == 1 &&
              SSL_CTX_use_certificate_file(ctx, (role + ".pem").c_str(), SSL_FILETYPE_PEM) == 1 &&
              (supplied ? SSL_CTX_use_PrivateKey(ctx, supplied) :
                          SSL_CTX_use_PrivateKey_file(ctx, (role + ".key").c_str(), SSL_FILETYPE_PEM)) == 1 &&
              SSL_CTX_check_private_key(ctx) == 1,
          "credentials");
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
  SSL_CTX_set_verify_depth(ctx, 1);
  SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
}
enum class BufferMode { library, compact };
class Credentials {
  Suite policy_;
  BufferMode mode_;
  fortiswire::Profile profile_;
  std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx_{SSL_CTX_new(DTLS_method()), SSL_CTX_free};

 public:
  Credentials(const std::string& role, Suite suite, BufferMode mode = BufferMode::compact,
              fortiswire::Profile profile = fortiswire::Profile::supervised, const char* ca = "ca.pem",
              EVP_PKEY* supplied = nullptr) : policy_(suite), mode_(mode), profile_(profile) {
    auto* ctx = ctx_.get();
    require(ctx && fortiswire::configure(ctx, profile_) && SSL_CTX_set_min_proto_version(ctx, DTLS1_2_VERSION) == 1 &&
                SSL_CTX_set_max_proto_version(ctx, DTLS1_2_VERSION) == 1 &&
                SSL_CTX_set_cipher_list(ctx, name(suite)) == 1,
            "datagram suite");
    // OpenSSL accepts a list when only one entry is recognized. A dual-suite
    // build must support both choices, including software-only peers.
    if (suite == Suite::aes_preferred) {
      auto* configured = SSL_CTX_get_ciphers(ctx);
      bool aes = false, chacha = false;
      for (int i = 0; i < sk_SSL_CIPHER_num(configured); ++i) {
        std::string_view cipher = SSL_CIPHER_get_name(sk_SSL_CIPHER_value(configured, i));
        aes |= cipher == name(Suite::aes128);
        chacha |= cipher == name(Suite::chacha);
      }
      require(aes && chacha, "incomplete DTLS cipher policy");
      SSL_CTX_set_options(ctx, SSL_OP_CIPHER_SERVER_PREFERENCE);
    }
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
    const auto hw = detect_gcm_hardware();
    if (experimental::should_offer(suite, hw, experimental::hardware_available()))
      experimental::configure(ctx);
#endif
    // Local write cap only. Keep the full receive path for oversize rejection.
    if (mode == BufferMode::compact) require(SSL_CTX_set_max_send_fragment(ctx, 1500) == 1, "send fragment");
    verify_peers(ctx, role, ca, supplied);
    SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET | SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_QUERY_MTU);
  }
  fortiswire::Profile profile() const { return profile_; }
  Suite policy() const { return policy_; }
  BufferMode mode() const { return mode_; }
  void configure_listener(void (*configure)(SSL_CTX*)) { configure(ctx_.get()); }
  SSL* create() const { return SSL_new(ctx_.get()); }
};

using Time = std::chrono::steady_clock;
struct Lifetime {
  Time::time_point deadline = Time::now() + std::chrono::minutes(5);
  uint32_t remaining = 1u << 20;
  bool valid(Time::time_point now) const { return remaining && now < deadline; }
};

class PeerCertificate {
  std::unique_ptr<X509, decltype(&X509_free)> cert_{nullptr, X509_free};

 public:
  // Provisioned by the test controller, never learned from a connection.
  explicit PeerCertificate(const char* path) {
    std::unique_ptr<BIO, decltype(&BIO_free)> file(BIO_new_file(path, "r"), BIO_free);
    require(bool(file), "peer certificate file");
    cert_.reset(PEM_read_bio_X509(file.get(), nullptr, nullptr, nullptr));
    require(bool(cert_), "peer certificate");
  }
  const X509* certificate() const { return cert_.get(); }
  bool current() const {
    return cert_ && X509_cmp_current_time(X509_get0_notBefore(cert_.get())) < 0 &&
           X509_cmp_current_time(X509_get0_notAfter(cert_.get())) > 0;
  }
  bool same_pin(const PeerCertificate& other) const { return matches(other.cert_.get()); }
  bool matches(const X509* cert) const { return cert && cert_ && X509_cmp(cert_.get(), cert) == 0; }
};

// Thread confined. The connected socket selects a peer, mutual TLS proves its identity.
class Endpoint {
  friend struct Pair;
  friend class SegmentedIo;
  // Destroy SSL and its borrowing BIO before closing an adopted descriptor.
  std::optional<Socket> owned_;
  std::unique_ptr<SSL, decltype(&SSL_free)> ssl_;
  Lifetime lifetime_;
  Suite policy_;
  BufferMode mode_;
  fortiswire::Profile profile_;
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
  std::unique_ptr<experimental::Records> records_;
#endif
  bool retired_ = false;
  bool selected_ = false;
  bool retry(int result) {
    int err = SSL_get_error(ssl_.get(), result);
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) return true;
    retired_ = true;
    return false;
  }

 public:
  static constexpr Carrier carrier = Carrier::datagram;
  using Handle = std::unique_ptr<SSL, decltype(&SSL_free)>;
  Endpoint(const Credentials& credentials, const Socket& socket, bool server,
           Handle listener = {nullptr, SSL_free})
      : ssl_(listener ? std::move(listener) : Handle(credentials.create(), SSL_free)), policy_(credentials.policy()), mode_(credentials.mode()), profile_(credentials.profile()) {
#ifdef FW_AEGIS_LONDON
    // The disposable test client and server are bound to a single public endpoint.
    sockaddr_in london{};
    socklen_t length = sizeof london;
    auto* sa = reinterpret_cast<sockaddr*>(&london);
    require((server ? getsockname(socket.fd(), sa, &length) : getpeername(socket.fd(), sa, &length)) == 0 &&
            length == sizeof london && london.sin_family == AF_INET && london.sin_port == htons(41212) &&
            london.sin_addr.s_addr == inet_addr("138.68.172.190") && profile_ == fortiswire::Profile::internet,
            "unexpected AEGIS staging endpoint");
#elif defined(FW_AEGIS_LOOPBACK)
    // Fail closed before sending a ClientHello on any externally routed socket.
    (void)Socket::from_local(socket.fd());
#endif
    auto* ssl = ssl_.get();
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    require(ssl && getpeername(socket.fd(), reinterpret_cast<sockaddr*>(&addr), &len) == 0, "peer");
    // Preserve the verified ClientHello buffered by DTLSv1_listen.
    BIO* bio = SSL_get_rbio(ssl);
    const bool accepted = bio != nullptr;
    if (accepted) {
      require(server && SSL_get_fd(ssl) == socket.fd(), "listener socket");
    } else {
      bio = BIO_new_dgram(socket.fd(), BIO_NOCLOSE);
      require(bio, "BIO");
      SSL_set_bio(ssl, bio, bio);
    }
    require(BIO_ctrl_set_connected(bio, &addr) > 0 && DTLS_set_link_mtu(ssl, 1500) > 0 &&
                SSL_set1_host(ssl, server ? "client.test" : "server.test") == 1,
            "peer binding");
    if (accepted) return;
    if (server) SSL_set_accept_state(ssl);
    else SSL_set_connect_state(ssl);
  }
  bool ready() const {
    return ssl_ && selected_ && !retired_ && lifetime_.valid(Time::now()) && SSL_is_init_finished(ssl_.get()) &&
           SSL_get_verify_result(ssl_.get()) == X509_V_OK;
  }
  std::string_view negotiated_suite() const {
    return ready() ? SSL_get_cipher_name(ssl_.get()) : std::string_view{};
  }
  // Direct records use send/recv on the socket, bypassing the DTLS BIO.
  bool uses_datagram_bio() const {
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
    return !records_;
#else
    return true;
#endif
  }
  std::string_view data_suite() const {
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
    if (records_ && ready()) return experimental::data_cipher;
#endif
    return negotiated_suite();
  }
  bool step() {
    if (!ssl_ || retired_) return false;
    // Only a fresh handshake may create a new packet counter or replay window.
    if (selected_) return ready();
    if (!lifetime_.valid(Time::now())) { retired_ = true; return false; }
    ERR_clear_error();
    int n = SSL_do_handshake(ssl_.get());
    if (n != 1) return retry(n);
    // OpenSSL can complete a handshake without ALPN when the peer omits it.
    if (!fortiswire::negotiated(ssl_.get(), profile_) || !allows(policy_, SSL_get_cipher_name(ssl_.get()))) {
      retired_ = true;
      return false;
    }
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
#ifdef FW_REQUIRE_AEGIS
    if (!experimental::selected(ssl_.get())) {
      retired_ = true;
      return false;
    }
#endif
    if (experimental::selected(ssl_.get())) {
      records_ = std::make_unique<experimental::Records>();
      if (!records_->start(ssl_.get(), profile_)) {
        retired_ = true;
        return false;
      }
    }
#endif
    selected_ = true;
    // One attempt on admission, never per packet. OpenSSL retains pending buffers.
#if OPENSSL_VERSION_NUMBER >= 0x30500000L
    if (mode_ == BufferMode::compact && ready()) SSL_free_buffers(ssl_.get());
#else
    (void)mode_;
#endif
    return true;
  }
  // Let OpenSSL schedule retransmissions. The caller owns the overall deadline.
  Time::time_point wakeup(Time::time_point deadline) const {
    timeval t{};
    if (!ssl_ || retired_ || !DTLSv1_get_timeout(ssl_.get(), &t)) return deadline;
    return std::min(deadline, Time::now() + std::chrono::seconds(t.tv_sec) + std::chrono::microseconds(t.tv_usec));
  }
  bool on_timeout() {
    if (!ssl_ || retired_) return false;
    ERR_clear_error();
    if (DTLSv1_handle_timeout(ssl_.get()) >= 0) return true;
    retired_ = true;
    return false;
  }
  uint32_t writes_left() const { return lifetime_.remaining; }
  size_t capacity() const { return ready() ? std::min(max_plain, DTLS_get_data_mtu(ssl_.get())) : 0; }
  bool write(Bytes plain) {
    if (plain.empty() || plain.size() > capacity()) return false;
    ERR_clear_error();
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
    if (records_) {
      if (!records_->write(SSL_get_fd(ssl_.get()), plain)) { retired_ = true; return false; }
      --lifetime_.remaining;
      return true;
    }
#endif
    int n = SSL_write(ssl_.get(), plain.data(), int(plain.size()));
    // Never retry with a different buffer after an incomplete DTLS write.
    if (n != int(plain.size())) {
      retired_ = true;
      return false;
    }
    --lifetime_.remaining;
    return true;
  }
  // Read a full TLS plaintext to reject oversize input instead of accepting a truncated prefix.
  Bytes read(std::span<Byte, 16384> scratch) {
    if (!ready()) return {};
    ERR_clear_error();
#if defined(FW_AEGIS_LOOPBACK) || defined(FW_AEGIS_LONDON)
    if (records_) {
      const int fd = SSL_get_fd(ssl_.get());
      // Once the peer has sent an authenticated application record, its
      // handshake is complete. Avoid an extra syscall on every later packet.
      if (records_->received()) return records_->read(fd, scratch);
      Byte first;
      if (recv(fd, &first, 1, MSG_PEEK) != 1 || first == experimental::Records::marker)
        return records_->read(fd, scratch);
      // Leave retransmitted handshake flights to OpenSSL. Never accept
      // DTLS application data once both peers selected AEGIS.
      int result = SSL_read(ssl_.get(), scratch.data(), int(scratch.size()));
      if (result <= 0) retry(result);
      else retired_ = true;
      return {};
    }
#endif
    int n = SSL_read(ssl_.get(), scratch.data(), int(scratch.size()));
    if (n <= 0) {
      retry(n);
      return {};
    }
    if (size_t(n) > max_plain) return {};
    return scratch.first(n);
  }
  int owned_fd() const { return owned_ ? owned_->fd() : -1; }
  bool authorized_peer(const PeerCertificate& expected) const {
    return ready() && expected.matches(SSL_get0_peer_certificate(ssl_.get()));
  }
  bool authorized_server(const PeerCertificate& expected) const {
    return authorized_peer(expected) && SSL_is_server(ssl_.get());
  }
  bool same_association(const Endpoint& next) const {
    if (!ready() || !next.ready() || profile_ != next.profile_ || data_suite() != next.data_suite()) return false;
    auto* a = ssl_.get();
    auto* b = next.ssl_.get();
    auto same = [](const X509* x, const X509* y) { return x && y && X509_cmp(x, y) == 0; };
    return SSL_is_server(a) == SSL_is_server(b) && SSL_get_current_cipher(a) == SSL_get_current_cipher(b) &&
           same(SSL_get_certificate(a), SSL_get_certificate(b)) &&
           same(SSL_get0_peer_certificate(a), SSL_get0_peer_certificate(b));
  }
  void retire() { retired_ = true; }
};

struct Pair {
  Link link;
  Endpoint client, server;
  Pair(const Credentials& c, const Credentials& s) : client(c, link.a, false), server(s, link.b, true) {}
#ifdef FW_KERNEL_GUEST_TEST
  // Both sides inherit the earlier deadline, including time spent in DTLS.
  // Linux steady_clock and ktime_get_ns use CLOCK_MONOTONIC in the guest.
  uint64_t guest_deadline() const {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::min(client.lifetime_.deadline,server.lifetime_.deadline).time_since_epoch()).count();
  }
  void shorten_guest_lease(Time::time_point until) {
    client.lifetime_.deadline = std::min(client.lifetime_.deadline,until);
    server.lifetime_.deadline = std::min(server.lifetime_.deadline,until);
  }
  bool guest_client_installed = false;
  bool offload_test_server(int control) {
    if (!guest_client_installed || !client.retired_ || !server.ready() || !server.records_) return false;
    server.retired_ = true;
    return server.records_->handoff(control, link.b.fd(), guest_deadline(), true);
  }
  bool offload_test_client(int control) {
    if (!client.ready() || !client.records_ || !server.ready()) return false;
    client.retired_ = true;
    guest_client_installed = client.records_->handoff(control, link.a.fd(), guest_deadline(), false);
    return guest_client_installed;
  }
#endif
  // Transfer socket lifetime to the worker along with the authenticated endpoint.
  std::unique_ptr<Endpoint> take_client() { return take(client, link.a); }
  std::unique_ptr<Endpoint> take_server() { return take(server, link.b); }

 private:
  static std::unique_ptr<Endpoint> take(Endpoint& ep, Socket& socket) {
    require(ep.ready() && socket.fd() >= 0 && SSL_get_fd(ep.ssl_.get()) == socket.fd(), "endpoint ownership");
    auto result = std::make_unique<Endpoint>(std::move(ep));
    result->owned_.emplace(std::move(socket));
    return result;
  }

 public:
  bool establish(Time::time_point deadline = Time::now() + std::chrono::seconds(4)) {
    deadline = std::min(deadline, Time::now() + std::chrono::seconds(4));
    for (int i = 0; i < 64 && Time::now() < deadline; ++i) {
      if (!client.step() || !server.step()) break;
      if (client.ready() && server.ready() && Time::now() < deadline) return true;
      pollfd fds[] = {{link.a.fd(), POLLIN, 0}, {link.b.fd(), POLLIN, 0}};
      auto wake = client.wakeup(server.wakeup(deadline));
      auto wait = std::chrono::ceil<std::chrono::milliseconds>(wake - Time::now());
      int n = poll(fds, 2, std::max(0, int(wait.count())));
      if (n < 0 && errno != EINTR) break;
      if (Time::now() >= deadline) break;
      if (Time::now() >= wake && (!client.on_timeout() || !server.on_timeout())) break;
    }
    client.retire();
    server.retire();
    return false;
  }
};
}  // namespace vpn::lab
