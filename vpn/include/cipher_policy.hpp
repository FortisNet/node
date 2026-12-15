#pragma once
#include <cstdio>
#include <stdexcept>
#include <string_view>

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#elif defined(__linux__) && defined(__aarch64__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#elif defined(__APPLE__) && defined(__aarch64__)
#include <sys/sysctl.h>
#endif

namespace vpn::lab {
// These are CPU capabilities visible to this process, not measured speeds.
// The polynomial multiplier accelerates GHASH, the authentication part of GCM.
struct GcmHardware {
  bool aes = false;
  bool multiply = false;
  bool known = false;
  const char* source = "unknown";
  constexpr bool accelerated() const { return known && aes && multiply; }
};

inline constexpr GcmHardware x86_gcm_hardware(unsigned ecx) {
  return {bool(ecx & (1u << 25)), bool(ecx & (1u << 1)), true, "cpuid.1.ecx"};
}

inline GcmHardware detect_gcm_hardware() {
#if defined(__x86_64__) || defined(__i386__)
  unsigned a, b, c, d;
  if (__get_cpuid(1, &a, &b, &c, &d)) return x86_gcm_hardware(c);
#elif defined(__linux__) && defined(__aarch64__)
  const auto flags = getauxval(AT_HWCAP);
  if (flags) return {bool(flags & HWCAP_AES), bool(flags & HWCAP_PMULL), true, "AT_HWCAP"};
#elif defined(__APPLE__) && defined(__aarch64__)
  auto read = [](const char* key, int& value) {
    size_t length = sizeof(value);
    return sysctlbyname(key, &value, &length, nullptr, 0) == 0 && length == sizeof(value);
  };
  int aes = 0, pmull = 0;
  if (read("hw.optional.arm.FEAT_AES", aes) && read("hw.optional.arm.FEAT_PMULL", pmull))
    return {aes == 1, pmull == 1, true, "sysctlbyname"};
#endif
  return {};
}

// Fixed AES profiles are for comparative tests. The packaged workers use
// device_suites(). A restricted endpoint offers only ChaCha, in either role.
// Preserve the distinction between forced ChaCha and automatic selection on
// CPUs with AES rounds but no fast GHASH. Both use identical DTLS suites.
enum class Suite { aes128, aes256, chacha, aes_preferred, automatic_chacha };
inline constexpr Suite device_suites(GcmHardware hardware) {
  return hardware.accelerated() ? Suite::aes_preferred : Suite::automatic_chacha;
}
inline Suite device_suites() { return device_suites(detect_gcm_hardware()); }

inline constexpr const char* name(Suite s) {
  switch (s) {
    case Suite::aes128: return "ECDHE-ECDSA-AES128-GCM-SHA256";
    case Suite::aes256: return "ECDHE-ECDSA-AES256-GCM-SHA384";
    case Suite::automatic_chacha:
    case Suite::chacha: return "ECDHE-ECDSA-CHACHA20-POLY1305";
    case Suite::aes_preferred: return "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-CHACHA20-POLY1305";
  }
  throw std::invalid_argument("unknown suite");
}
inline constexpr bool allows(Suite policy, std::string_view negotiated) {
  if (policy == Suite::aes_preferred)
    return negotiated == name(Suite::aes128) || negotiated == name(Suite::chacha);
  return negotiated == name(policy);
}

inline int print_cipher_info() {
  const auto hw = detect_gcm_hardware();
  std::printf("source=%s aes=%s pclmul_or_pmull=%s local_dtls12_suites=%s\n", hw.source,
              hw.known ? (hw.aes ? "yes" : "no") : "unknown",
              hw.known ? (hw.multiply ? "yes" : "no") : "unknown", name(device_suites(hw)));
  return 0;
}
}  // namespace vpn::lab
