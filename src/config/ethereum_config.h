#pragma once

#include "provider_runtime_config.h"

namespace fortis::config {

bool ReadPrivateConfigFile(const char* path, char* output, size_t capacity);
bool LoadEthereumProviderConfig(const char* profile_path, const char* checkpoint_path,
                                ProviderRuntimeConfig& config, char* error, size_t error_capacity);

}  // namespace fortis::config
