#pragma once

#include <mbedtls/x509_crt.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>

#include <memory>
#include <string_view>

namespace fortis::crypto::tls {
using Server = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
using Session = std::unique_ptr<SSL, decltype(&SSL_free)>;

inline constexpr int kWantRead = -2;
inline constexpr int kWantWrite = -3;
inline constexpr int kIoError = -1;

inline int SelectAlpn(SSL*, const unsigned char** protocol, unsigned char* length, const unsigned char* offered,
                      unsigned int offered_length, void*) {
  static constexpr unsigned char http11[] = {8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
  unsigned char* selected = nullptr;
  if (SSL_select_next_proto(&selected, length, http11, sizeof(http11), offered, offered_length) !=
      OPENSSL_NPN_NEGOTIATED)
    return SSL_TLSEXT_ERR_ALERT_FATAL;
  *protocol = selected;
  return SSL_TLSEXT_ERR_OK;
}

inline Server MakeServer(const mbedtls_x509_crt& chain, std::string_view secret) {
  Server server(nullptr, SSL_CTX_free);
  if (OPENSSL_init_ssl(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr) != 1) return server;
  server.reset(SSL_CTX_new(TLS_server_method()));
  if (!server) return server;
  std::unique_ptr<BIO, decltype(&BIO_free)> pem(BIO_new_mem_buf(secret.data(), static_cast<int>(secret.size())),
                                                BIO_free);
  const auto no_password = [](char*, int, int, void*) { return 0; };
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      pem ? PEM_read_bio_PrivateKey(pem.get(), nullptr, no_password, nullptr) : nullptr, EVP_PKEY_free);
  if (!key || SSL_CTX_use_PrivateKey(server.get(), key.get()) != 1 ||
      SSL_CTX_set_min_proto_version(server.get(), TLS1_3_VERSION) != 1 ||
      SSL_CTX_set_ciphersuites(server.get(),
                               "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256") != 1 ||
      SSL_CTX_set1_groups_list(server.get(), "X25519MLKEM768/X25519:P-256:P-384:P-521:X448") != 1 ||
      SSL_CTX_set_num_tickets(server.get(), 0) != 1) {
    server.reset();
    return server;
  }
  for (const auto* entry = &chain; entry && entry->raw.p; entry = entry->next) {
    const unsigned char* der = entry->raw.p;
    std::unique_ptr<X509, decltype(&X509_free)> cert(d2i_X509(nullptr, &der, static_cast<long>(entry->raw.len)),
                                                     X509_free);
    if (!cert || (entry == &chain ? SSL_CTX_use_certificate(server.get(), cert.get())
                                  : SSL_CTX_add1_chain_cert(server.get(), cert.get())) != 1) {
      server.reset();
      return server;
    }
  }
  if (SSL_CTX_check_private_key(server.get()) != 1) {
    server.reset();
    return server;
  }
  SSL_CTX_set_session_cache_mode(server.get(), SSL_SESS_CACHE_OFF);
  SSL_CTX_set_alpn_select_cb(server.get(), SelectAlpn, nullptr);
  return server;
}

inline Session Accept(SSL_CTX* server, int socket) {
  Session session(server ? SSL_new(server) : nullptr, SSL_free);
  if (session && SSL_set_fd(session.get(), socket) != 1) session.reset();
  return session;
}

inline int TranslateError(SSL* session, int result) {
  switch (SSL_get_error(session, result)) {
    case SSL_ERROR_WANT_READ: return kWantRead;
    case SSL_ERROR_WANT_WRITE: return kWantWrite;
    case SSL_ERROR_ZERO_RETURN: return 0;
    default: return kIoError;
  }
}

inline int Handshake(SSL* session) {
  ERR_clear_error();
  const int result = SSL_accept(session);
  return result == 1 ? 1 : TranslateError(session, result);
}

inline int Read(SSL* session, void* bytes, size_t size) {
  ERR_clear_error();
  const int result = SSL_read(session, bytes, static_cast<int>(size));
  return result > 0 ? result : TranslateError(session, result);
}

inline int Write(SSL* session, const void* bytes, size_t size) {
  ERR_clear_error();
  const int result = SSL_write(session, bytes, static_cast<int>(size));
  return result > 0 ? result : TranslateError(session, result);
}
}  // namespace fortis::crypto::tls
