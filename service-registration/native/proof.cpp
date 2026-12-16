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
  uint64_t previous = 0;
  for (const auto algorithm : kAlgorithms) {
    const auto key = Next(identity);
    Check(key.size() == SizesOf(algorithm).public_key);
    if (algorithm == Algorithm::Secp256k1)
      Check(Bytes(key.begin(), key.end()) == roots->account);
    const auto proof = DecodeStamped(Next(signatures));
    Check(
        proof && proof->stamp.machine == machine->machine &&
        proof->stamp.sequence > previous && proof->stamp.time >= issued &&
        proof->stamp.time <= issued + 10 &&
        Verify(algorithm, key, label, message, proof->stamp, proof->signature));
    previous = proof->stamp.sequence;
  }
  Check(identity.empty() && signatures.empty());
}
}  // namespace

int main(int argc, char** argv) try {
  using namespace fortis::keys;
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
