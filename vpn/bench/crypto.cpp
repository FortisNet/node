#include "loopback.hpp"
#include "metrics.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <array>
#include <cstring>
#include <memory>

namespace {
using namespace vpn::lab;
using Context = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

// Standalone primitive cost only. Network keys and counters stay inside DTLS.
class Trial {
  Context enc{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free}, dec{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
  unsigned char iv[12]{}, input[1500]{}, ciphertext[1516]{}, output[1516]{}, tag[16]{};
  uint64_t counter = 0;

 public:
  explicit Trial(const EVP_CIPHER* algorithm) {
    unsigned char key[32];
    require(enc && dec && RAND_bytes(key, sizeof(key)) == 1 &&
                EVP_EncryptInit_ex2(enc.get(), algorithm, key, nullptr, nullptr) == 1 &&
                EVP_DecryptInit_ex2(dec.get(), algorithm, key, nullptr, nullptr) == 1,
            "init");
    OPENSSL_cleanse(key, sizeof(key));
  }
  bool roundtrip(int size, bool tamper = false) {
    require(++counter != 0, "exhausted");
    std::memcpy(iv + 4, &counter, 8);
    int n = 0, last = 0;
    require(EVP_EncryptInit_ex2(enc.get(), nullptr, nullptr, iv, nullptr) == 1 &&
                EVP_EncryptUpdate(enc.get(), ciphertext, &n, input, size) == 1 &&
                EVP_EncryptFinal_ex(enc.get(), ciphertext + n, &last) == 1 && n + last == size &&
                EVP_CIPHER_CTX_ctrl(enc.get(), EVP_CTRL_AEAD_GET_TAG, 16, tag) == 1,
            "seal");
    if (tamper) tag[0] ^= 1;
    require(EVP_DecryptInit_ex2(dec.get(), nullptr, nullptr, iv, nullptr) == 1 &&
                EVP_CIPHER_CTX_ctrl(dec.get(), EVP_CTRL_AEAD_SET_TAG, 16, tag) == 1 &&
                EVP_DecryptUpdate(dec.get(), output, &n, ciphertext, size) == 1,
            "open");
    return EVP_DecryptFinal_ex(dec.get(), output + n, &last) == 1 && n + last == size &&
           !std::memcmp(output, input, size);
  }
};
}  // namespace
int main() {
  header();
  for (auto cipher : {EVP_aes_128_gcm(), EVP_aes_256_gcm(), EVP_chacha20_poly1305()}) {
    Trial run(cipher);
    require(!run.roundtrip(64, true), "accepted modified tag");
    for (int trial = 0; trial < 3; ++trial)
      for (int size : sizes) {
        for (int i = 0; i < 1024; ++i) require(run.roundtrip(size_at(size, i)), "warmup");
        constexpr int count = 30000;
        Meter meter(count);
        int64_t bytes = 0;
        for (int i = 0; i < count; ++i) {
          auto now = Clock::now();
          int n = size_at(size, i);
          require(run.roundtrip(n), "mismatch");
          bytes += n;
          meter.sample(now);
        }
        meter.report(EVP_CIPHER_get0_name(cipher), size, trial, count, bytes, 0);
      }
  }
}
