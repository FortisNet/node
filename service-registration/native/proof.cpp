#include <fortisauth/auth.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <stdexcept>

#include "../registration.h"

namespace {
using namespace fortis::keys;
using registration::label;
void Check(bool ok) {
  if (!ok) throw std::runtime_error("invalid registration");
}

View Next(View& input) {
  Check(input.size() >= 2);
  const size_t n = input[0] * 256U + input[1];
  input = input.subspan(2);
  Check(n > 0 && n <= input.size());
  const auto result = input.first(n);
  input = input.subspan(n);
  return result;
}

// A new boot produces a new signed time. Only that evidence may change.
// Never substitute a different machine, root manifest or runtime public key.
void VerifyReboot(View input, std::string_view did) {
  auto approved = Next(input);
  auto current = Next(input);
  Check(input.empty());
  const auto manifest = Next(approved);
  Check(std::ranges::equal(manifest, Next(current)));
  const auto roots = ParseManifest(manifest);
  Check(roots && DidOf(manifest) == did);
  const auto before = VerifyStatement(Next(approved), roots->update_root, did);
  const auto after = VerifyStatement(Next(current), roots->update_root, did);
  Check(before && after && before->machine == after->machine &&
        before->machine_public_key == after->machine_public_key);
  for (unsigned i = 0; i < 3; ++i)
    Check(std::ranges::equal(Next(approved), Next(current)));
  Check(approved.empty() && current.empty());
}

void VerifyRecord(View input, std::string_view did,
                  std::string_view timestamp) {
  uint64_t issued = 0;
  const auto end = timestamp.data() + timestamp.size();
  const auto parsed = std::from_chars(timestamp.data(), end, issued);
  Check(parsed.ec == std::errc{} && parsed.ptr == end && issued > 0 &&
        issued < 10000000000ULL);
  auto identity = Next(input);
  const auto message = Next(input);
  auto signatures = Next(input);
  Check(input.empty() && message.size() <= 2048);
  const auto manifest = Next(identity);
  const auto roots = ParseManifest(manifest);
  Check(roots && DidOf(manifest) == did);
  const auto machine = VerifyStatement(Next(identity), roots->update_root, did);
  Check(machine.has_value());
  // The caller pins the complete identity bundle. The machine statement
  // authenticates the machine ID, not arbitrary runtime PQ keys.
  auto take = [](View& frame) {
    const auto bytes = Next(frame);
    return Bytes(bytes.begin(), bytes.end());
  };
  const fortis::auth::Peer peer{std::string(did), machine->machine,
                               take(identity), take(identity), take(identity)};
  const fortis::auth::Proof proof{take(signatures), take(signatures),
                                 take(signatures)};
  Check(identity.empty() && signatures.empty() &&
        peer.secp256k1 == roots->account &&
        fortis::auth::VerifyAll(peer, label, message, proof, issued, issued + 10));
}
}  // namespace

int main(int argc, char** argv) try {
  using namespace fortis::keys;
  if (argc == 3 && std::string_view(argv[1]) == "verify-reboot") {
    std::array<uint8_t, 30005> pair{};
    std::cin.read(reinterpret_cast<char*>(pair.data()), pair.size());
    Check(std::cin.eof() && std::cin.gcount() > 0);
    VerifyReboot(View(pair.data(), static_cast<size_t>(std::cin.gcount())), argv[2]);
    return 0;
  }
  Check(argc == 4 && std::string_view(argv[1]) == "verify");
  std::array<uint8_t, 24577> buffer{};
  std::cin.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
  Check(std::cin.eof() && std::cin.gcount() > 0);
  VerifyRecord(View(buffer.data(), static_cast<size_t>(std::cin.gcount())),
               argv[2], argv[3]);
  return 0;
} catch (...) {
  std::cerr << "Fortis service proof rejected\n";
  return 1;
}
