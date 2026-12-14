#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#ifdef _WIN32
#ifdef fortiswire_EXPORTS
#define FW_API __declspec(dllexport)
#else
#define FW_API __declspec(dllimport)
#endif
#else
#define FW_API __attribute__((visibility("default")))
#endif
FW_API uint32_t fw_abi_version(void);
FW_API uint32_t fw_inner_mtu(void);
FW_API uint32_t fw_self_test(void);
// Plaintext only. Route is eight bytes (source then destination in network
// order). Returns the validated packet count or zero. No borrowed data escapes.
FW_API uint32_t fw_validate_record(const uint8_t* data, uint32_t size, const uint8_t* route);
#ifdef __cplusplus
}
#endif
