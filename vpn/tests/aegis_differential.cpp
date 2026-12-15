// Test-only cross-check. libsodium exposes only the 32-byte AEGIS tag.
// Compare that tag and both ciphertexts. Never truncate it to a 16-byte tag.
#include "record.hpp"
#include <aegis.h>
#include <sodium.h>
#include <algorithm>
#include <array>
#include <cstdio>

int main() {
  using namespace vpn;
  static_assert(crypto_aead_aegis128l_ABYTES == 32);
  if (sodium_init() < 0 || aegis_init() != 0) return 1;
  std::array<Byte, max_plain> input{}, reference{}, short_tag_body{}, long_tag_body{}, output{};
  std::array<Byte, 16> key{}, nonce{}, tag{};
  std::array<Byte, 32> reference_tag{}, long_tag{};
  std::array<Byte, 5> header{0xe1, 0, 0, 0, 0};
  for (size_t i = 0; i < input.size(); ++i) input[i] = Byte(i * 37 + 11);
  for (size_t n = 1; n <= max_plain; ++n) {
    for (size_t i = 0; i < 4; ++i) nonce[15-i] = header[4-i] = Byte(n >> (8*i));
    unsigned long long count = 0;
    if (crypto_aead_aegis128l_encrypt_detached(reference.data(), reference_tag.data(), &count,
          input.data(), n, header.data(), header.size(), nullptr, nonce.data(), key.data()) != 0 ||
        count != reference_tag.size() ||
        aegis128l_encrypt_detached(long_tag_body.data(), long_tag.data(), long_tag.size(),
          input.data(), n, header.data(), header.size(), nonce.data(), key.data()) != 0 ||
        long_tag != reference_tag || !std::equal(reference.begin(), reference.begin()+n, long_tag_body.begin()) ||
        aegis128l_encrypt_detached(short_tag_body.data(), tag.data(), tag.size(),
          input.data(), n, header.data(), header.size(), nonce.data(), key.data()) != 0 ||
        !std::equal(reference.begin(), reference.begin()+n, short_tag_body.begin()) ||
        aegis128l_decrypt_detached(output.data(), reference.data(), n, tag.data(), tag.size(),
          header.data(), header.size(), nonce.data(), key.data()) != 0 ||
        !std::equal(input.begin(), input.begin()+n, output.begin())) {
      std::fprintf(stderr, "AEGIS mismatch at length %zu\n", n);
      return 1;
    }
  }
  std::printf("AEGIS checked lengths 1..%zu against libsodium %s\n", max_plain, sodium_version_string());
}
