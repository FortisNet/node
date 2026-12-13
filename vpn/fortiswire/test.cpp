#include <fortiswire/api.h>
#include <fortiswire/access.hpp>
#include <fortiswire/worker.hpp>
#include <fortiswire/adaptive.hpp>
#include <cstdio>

namespace {
bool validate_route() {
  // Hand-built single UDP record, separate from the library's aggregate self-test.
  uint8_t addresses[]{192, 0, 2, 1, 192, 0, 2, 2};
  uint8_t record[]{1, 1, 0, 0, 0, 28, 0x45, 0, 0, 28, 0, 0, 0, 0, 64, 17, 0xf6, 0xcd,
                   192, 0, 2, 1, 192, 0, 2, 2, 0, 1, 0, 2, 0, 8, 0, 0};
  if (fw_validate_record(record, sizeof(record), addresses) != 1) return false;
  for (uint32_t i = 0; i < sizeof(record); ++i)
    if (fw_validate_record(record, i, addresses)) return false;
  for (auto& byte : addresses) {
    byte ^= 1;
    if (fw_validate_record(record, sizeof(record), addresses)) return false;
    byte ^= 1;
  }
  record[1] = 2;
  return !fw_validate_record(record, sizeof(record), addresses);
}
}  // namespace

int main() {
  uint8_t invalid[8]{};
  auto strict = [](vpn::Bytes key) noexcept { return key.size() == 1 && key[0] == 42; };
  uint8_t accepted[]{42};
  if (vpn::canConnect(accepted, nullptr) || vpn::canConnect(invalid, strict) ||
      !vpn::canConnect(accepted, strict)) return 1;
  if (fw_abi_version() != 1 || fw_inner_mtu() != 1420 || !fw_self_test() || !validate_route() ||
      fw_validate_record(nullptr, 1, invalid) || fw_validate_record(invalid, 8, nullptr) ||
      fw_validate_record(invalid, UINT32_MAX, invalid) || fw_validate_record(invalid, 8, invalid)) {
    std::fputs("FortisWire codec contract failed\n", stderr);
    return 1;
  }
}
