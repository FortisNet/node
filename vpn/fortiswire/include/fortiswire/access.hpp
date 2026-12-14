#pragma once
#include "packet.hpp"

namespace vpn {
// Evaluate a borrowed key synchronously before granting a route. The caller supplies the policy. No implicit production approval.
using AccessPolicy = bool (*)(Bytes) noexcept;
inline bool canConnect(Bytes key, AccessPolicy policy) noexcept {
  return policy && policy(key);
}
}  // namespace vpn
