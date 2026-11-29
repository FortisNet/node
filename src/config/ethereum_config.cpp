#include "ethereum_config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fortis::config {

bool ReadPrivateConfigFile(const char* path, char* output, size_t capacity) {
  const int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat info{};
  const bool private_regular_file = fstat(fd, &info) == 0 &&
      S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
      (info.st_mode & 077) == 0 && info.st_size > 0 &&
      static_cast<uint64_t>(info.st_size) < capacity;
  size_t length = 0;
  bool ok = private_regular_file;
  while (ok && length < capacity) {
    const ssize_t read_count = read(fd, output + length, capacity - length);
    if (read_count < 0 && errno == EINTR) continue;
    if (read_count < 0) ok = false;
    if (read_count <= 0) break;
    length += static_cast<size_t>(read_count);
  }
  close(fd);
  if (!ok || length != static_cast<size_t>(info.st_size) ||
      length >= capacity || memchr(output, '\0', length)) return false;
  if (length && output[length - 1] == '\n') --length;
  if (length && output[length - 1] == '\r') --length;
  output[length] = '\0';
  return length != 0;
}

namespace {

template <size_t N>
bool store_field(char (&destination)[N], const char* input) {
  const size_t size = strlen(input);
  if (size >= N) return false;
  memcpy(destination, input, size + 1);
  return true;
}

bool public_rpc_label(const char* text) {
  if (!*text) return false;
  for (; *text; ++text) {
    if (!(*text >= 'a' && *text <= 'z') && !(*text >= '0' && *text <= '9') &&
        *text != '-' && *text != '_') return false;
  }
  return true;
}

bool ethereum_hex(const char* value, size_t min, size_t max) {
  const size_t length = strlen(value);
  if (length < min || length > max || value[0] != '0' || value[1] != 'x') return false;
  return strspn(value + 2, "0123456789abcdef") == length - 2;
}

bool load_ethereum_profile(const char* path, ProviderRuntimeConfig& config) {
  char contents[2200];
  if (!ReadPrivateConfigFile(path, contents, sizeof(contents))) return false;
  char* next = nullptr;
  for (char* line = strtok_r(contents, "\n", &next); line; line = strtok_r(nullptr, "\n", &next)) {
    if (config.ethereum_rpc_count == kMaxEthereumProviders) return false;
    auto& entry = config.ethereum_rpcs[config.ethereum_rpc_count];
    char* fields = nullptr;
    const char* source = strtok_r(line, " \t\r", &fields);
    const char* group = strtok_r(nullptr, " \t\r", &fields);
    const char* capability = strtok_r(nullptr, " \t\r", &fields);
    const char* url = strtok_r(nullptr, " \t\r", &fields);
    if (!source || !group || !capability || !url || strtok_r(nullptr, " \t\r", &fields) ||
        !public_rpc_label(source) || !public_rpc_label(group) ||
        !store_field(entry.source, source) ||
        !store_field(entry.group, group) ||
        !store_field(entry.url, url) ||
        strncmp(url, "https://", 8) != 0 || !url[8] || strchr(url, '#') || strchr(url, '\\')) return false;
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(url); *c; ++c)
      if (*c < 33 || *c > 126) return false;
    const size_t authority_length = strcspn(url + 8, "/?");
    if (!authority_length || memchr(url + 8, '@', authority_length)) return false;
    if (strcmp(capability, "proof") == 0) entry.proofs = true;
    else if (strcmp(capability, "read") != 0) return false;
    for (size_t i = 0; i < config.ethereum_rpc_count; ++i) {
      if (strcmp(entry.source, config.ethereum_rpcs[i].source) == 0 ||
          strcmp(entry.url, config.ethereum_rpcs[i].url) == 0) return false;
    }
    ++config.ethereum_rpc_count;
  }
  return config.ethereum_rpc_count > 0;
}

bool load_ethereum_checkpoint(const char* path, EthereumCheckpoint& checkpoint) {
  char contents[256];
  if (!ReadPrivateConfigFile(path, contents, sizeof(contents)) || strchr(contents, '\n')) return false;
  char* fields = nullptr;
  const char* chain = strtok_r(contents, " \t\r", &fields);
  const char* height = strtok_r(nullptr, " \t\r", &fields);
  const char* hash = strtok_r(nullptr, " \t\r", &fields);
  const char* root = strtok_r(nullptr, " \t\r", &fields);
  const char* timestamp = strtok_r(nullptr, " \t\r", &fields);
  if (!chain || !height || !hash || !root || !timestamp || strtok_r(nullptr, " \t\r", &fields) ||
      strcmp(chain, "1") != 0 || !ethereum_hex(height, 3, 18) || height[2] == '0' ||
      !ethereum_hex(hash, 66, 66) || !ethereum_hex(root, 66, 66) || strlen(timestamp) > 16 ||
      strspn(timestamp, "0123456789") != strlen(timestamp) ||
      !store_field(checkpoint.height, height) ||
      !store_field(checkpoint.hash, hash) ||
      !store_field(checkpoint.state_root, root)) return false;
  checkpoint.timestamp_ms = strtoll(timestamp, nullptr, 10);
  return checkpoint.timestamp_ms > 0 && checkpoint.timestamp_ms <= 9007199254740991LL;
}

}  // namespace

bool LoadEthereumProviderConfig(const char* profile_path, const char* checkpoint_path,
                                ProviderRuntimeConfig& config, char* error, size_t error_capacity) {
  if (profile_path && *profile_path && !load_ethereum_profile(profile_path, config)) {
    if (error && error_capacity) snprintf(error, error_capacity, "Invalid FORTIS_ETHEREUM_RPC_PROFILE_FILE");
    return false;
  }
  if (checkpoint_path && *checkpoint_path && !load_ethereum_checkpoint(checkpoint_path, config.ethereum_checkpoint)) {
    if (error && error_capacity) snprintf(error, error_capacity, "Invalid FORTIS_ETHEREUM_CHECKPOINT_FILE");
    return false;
  }
  return true;
}

}  // namespace fortis::config
