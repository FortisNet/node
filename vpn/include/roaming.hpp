#pragma once
// Included only by the Linux shared gateway. One secret per roaming slot,
// created after fork. No address table or authorization state in the cookie.
class RoamingCookie {
  std::array<unsigned char, 32> key_{};
  using Tag = std::array<unsigned char, 32>;

  static uint64_t window() {
    return std::chrono::duration_cast<std::chrono::seconds>(Time::now().time_since_epoch()).count() / 10;
  }

  static bool tag(SSL* ssl, uint64_t epoch, Tag& result) {
    auto* self = static_cast<RoamingCookie*>(SSL_get_app_data(ssl));
    sockaddr_storage storage{};
    if (!self || BIO_dgram_get_peer(SSL_get_rbio(ssl), &storage) <= 0 ||
        storage.ss_family != AF_INET) return false;
    auto& peer = reinterpret_cast<const sockaddr_in&>(storage);
    std::array<unsigned char, 14> input{};
    std::memcpy(input.data(), &peer.sin_addr.s_addr, 4);
    std::memcpy(input.data() + 4, &peer.sin_port, 2);
    std::memcpy(input.data() + 6, &epoch, 8);
    unsigned size = 0;
    return HMAC(EVP_sha256(), self->key_.data(), self->key_.size(), input.data(), input.size(),
                result.data(), &size) && size == result.size();
  }

  static int generate(SSL* ssl, unsigned char* out, unsigned* length) {
    Tag mac{};
    if (!tag(ssl, window(), mac)) return 0;
    std::memcpy(out, mac.data(), mac.size());
    *length = mac.size();
    return 1;
  }

  static int verify(SSL* ssl, const unsigned char* data, unsigned length) {
    Tag mac{};
    if (length != mac.size()) return 0;
    auto now = window();
    for (auto epoch : {now, now - 1})
      if (tag(ssl, epoch, mac) && !CRYPTO_memcmp(mac.data(), data, length)) return 1;
    return 0;
  }

  // DTLSv1_listen loops after sending a challenge. Yield to established
  // sessions after one datagram, even if the receive queue stays full.
  static long one_packet(BIO* bio, int op, const char*, size_t, int, long, int result, size_t*) {
    if (op == BIO_CB_READ && BIO_number_read(bio)) {
      BIO_set_retry_read(bio);
      return -1;
    }
    return result;
  }

 public:
  RoamingCookie() { require(RAND_priv_bytes(key_.data(), key_.size()) == 1, "cookie secret"); }
  ~RoamingCookie() { OPENSSL_cleanse(key_.data(), key_.size()); }

  static void configure(SSL_CTX* ctx) {
    SSL_CTX_set_cookie_generate_cb(ctx, generate);
    SSL_CTX_set_cookie_verify_cb(ctx, verify);
  }

  Endpoint::Handle listen(Socket& socket, const Credentials& keys, const sockaddr_in& local) {
    // Discard non-handshake traffic and oversized datagrams before SSL
    // allocation. This listener is the socket's only reader.
    unsigned char type{};
    auto size_in = recv(socket.fd(), &type, 1, MSG_PEEK | MSG_TRUNC);
    if (size_in < 0) return {nullptr, SSL_free};
    if (type != 22 || size_in < 67 || size_in > 1500) {
      recv(socket.fd(), &type, 1, 0);
      return {nullptr, SSL_free};
    }
    Endpoint::Handle ssl(keys.create(), SSL_free);
    std::unique_ptr<BIO_ADDR, decltype(&BIO_ADDR_free)> addr(BIO_ADDR_new(), BIO_ADDR_free);
    require(ssl && addr && SSL_set_app_data(ssl.get(), this), "cookie listener");
    BIO* bio = BIO_new_dgram(socket.fd(), BIO_NOCLOSE);
    require(bio, "cookie BIO");
    SSL_set_bio(ssl.get(), bio, bio);
    SSL_set_accept_state(ssl.get());
    BIO_set_callback_ex(bio, one_packet);
    int status = DTLSv1_listen(ssl.get(), addr.get());
    BIO_set_callback_ex(bio, nullptr);
    if (status <= 0 || BIO_ADDR_family(addr.get()) != AF_INET) return {nullptr, SSL_free};
    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = BIO_ADDR_rawport(addr.get());
    size_t size = sizeof(peer.sin_addr);
    if (!peer.sin_port || !BIO_ADDR_rawaddress(addr.get(), &peer.sin_addr, &size) ||
        size != sizeof(peer.sin_addr) || peer.sin_addr.s_addr == local.sin_addr.s_addr ||
        connect(socket.fd(), reinterpret_cast<sockaddr*>(&peer), sizeof(peer)) != 0)
      return {nullptr, SSL_free};
    return ssl;
  }
};
