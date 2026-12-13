// Linked only into the desktop debug preview. No connection or key storage.
#include <fortiswire/access.hpp>
#include <fortiswire/api.h>

#ifdef NDEBUG
#error The test access policy must never be compiled into a release build
#endif
namespace {
bool acceptTestKey(vpn::Bytes) noexcept { return true; }
}  // namespace

extern "C" FW_API uint32_t fw_preview_can_connect(const uint8_t* key, uint32_t size) {
  if (!key && size) return 0;
  return vpn::canConnect({key, size}, acceptTestKey);
}
