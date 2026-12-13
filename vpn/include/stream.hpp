#pragma once
#include "session.hpp"
#include <netinet/tcp.h>

namespace vpn::lab {
class StreamCredentials {
  std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx_{SSL_CTX_new(TLS_method()), SSL_CTX_free};

 public:
  explicit StreamCredentials(const std::string& role) {
    auto* ctx = ctx_.get();
    require(ctx && SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) == 1 &&
                SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION) == 1 &&
                SSL_CTX_set_ciphersuites(ctx, "TLS_AES_128_GCM_SHA256") == 1 && SSL_CTX_set_num_tickets(ctx, 0) == 1,
            "stream suite");
    verify_peers(ctx, role);
  }
  SSL* create() const { return SSL_new(ctx_.get()); }
};

// Feed only authenticated bytes and read no more than requested().
class StreamFrame {
  Buffer pending_{};
  size_t used_ = 0, target_ = 2;
  bool invalid_ = false;

 public:
  bool invalid() const { return invalid_; }
  std::span<Byte> requested() {
    if (invalid_) return {};
    return std::span(pending_).subspan(used_, target_ - used_);
  }
  Bytes commit(size_t n) {
    if (invalid_ || n > target_ - used_) {
      invalid_ = true;
      return {};
    }
    used_ += n;
    if (used_ != target_) return {};
    used_ = 0;
    if (target_ == 2) {
      target_ = read16(pending_, 0);
      invalid_ = target_ < 34 || target_ > max_plain;
      return {};
    }
    const size_t length = std::exchange(target_, 2);
    return Bytes(pending_).first(length);
  }
};
class Stream {
  std::unique_ptr<SSL, decltype(&SSL_free)> ssl_;
  Lifetime life_;
  StreamFrame input_;
  bool retired_ = false;
  bool retry(int result) {
    int err = SSL_get_error(ssl_.get(), result);
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) return true;
    retired_ = true;
    return false;
  }

 public:
  static constexpr Carrier carrier = Carrier::stream;
  Stream(const StreamCredentials& ctx, int fd, bool server) : ssl_(ctx.create(), SSL_free) {
    auto* ssl = ssl_.get();
    const int on = 1;
    require(ssl && setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on)) == 0 &&
                fcntl(fd, F_SETFL, O_NONBLOCK) == 0 && SSL_set_fd(ssl, fd) == 1 &&
                SSL_set1_host(ssl, server ? "client.test" : "server.test") == 1,
            "stream peer");
    if (server) SSL_set_accept_state(ssl);
    else SSL_set_connect_state(ssl);
  }
  bool ready() const {
    return ssl_ && !retired_ && life_.valid(Time::now()) && SSL_is_init_finished(ssl_.get()) &&
           SSL_get_verify_result(ssl_.get()) == X509_V_OK;
  }
  bool step() {
    if (!ssl_ || retired_) return false;
    if (ready()) return true;
    ERR_clear_error();
    int n = SSL_do_handshake(ssl_.get());
    return n == 1 || retry(n);
  }
  size_t capacity() const { return max_plain; }
  bool write(Bytes plain) {
    if (!ready() || plain.size() < 34 || plain.size() > max_plain) return false;
    Buffer frame;
    write16(frame, 0, plain.size());
    std::memcpy(frame.data() + 2, plain.data(), plain.size());
    ERR_clear_error();
    int n = SSL_write(ssl_.get(), frame.data(), int(plain.size() + 2));
    if (n != int(plain.size() + 2)) {
      retired_ = true;
      return false;
    }
    --life_.remaining;
    return true;
  }
  Bytes read(std::span<Byte, 16384> scratch) {
    if (!ready()) return {};
    // A stream may split a length or body at any byte. Bound reads per turn.
    for (int i = 0; i < 2; ++i) {
      ERR_clear_error();
      auto buf = input_.requested();
      int n = SSL_read(ssl_.get(), buf.data(), int(buf.size()));
      if (n <= 0) {
        retry(n);
        return {};
      }
      Bytes frame = input_.commit(size_t(n));
      if (input_.invalid()) {
        retired_ = true;
        return {};
      }
      if (!frame.empty()) {
        std::memcpy(scratch.data(), frame.data(), frame.size());
        return scratch.first(frame.size());
      }
    }
    return {};
  }
};
}  // namespace vpn::lab
