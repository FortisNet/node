#pragma once
#include <optional>
#include <string>
#include <string_view>

#include "key_client.h"

namespace registration {
using std::string;
using std::string_view;
inline constexpr string_view minimumVPNOS = "0.9.0";
inline constexpr string_view label = "service.registration.v1";
inline constexpr string_view socketPath = "/run/fortis-keys/node.sock";
inline constexpr size_t maxReport = 10240;
struct Hardware {
  string architecture, model;
  uint64_t cpus = 0, memory = 0, storage = 0;
};
struct Facts {
  string config, image, manifest, gateway, kernel, health;
  Hardware hardware;
  bool driver = false;
  string observation{};
};
struct Times {
  uint64_t total = 0, idle = 0;
};
struct Report {
  string message;
  bool ready;
  // Scheduling metadata only. It never changes the signed timestamp.
  int refreshSeconds = 10;
};
struct Identity {
  string did;
  fortis::keys::Bytes bundle;
};
bool Supported(string_view version);
bool Hex(string_view value, size_t size);
Times Cpu(string_view line);
std::optional<int> Load(Times previous, Times current);
Facts Sample();
Report Compose(const Facts&, string_view did, string_view epoch, int64_t now,
               std::optional<int> load);
Identity Identify(string_view socket);
string Base64(fortis::keys::View bytes);
string Sign(string_view socket, const Report&);
string Exchange(string_view body);
}  // namespace registration
