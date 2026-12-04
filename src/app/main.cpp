#include "exception_boundary.h"
#include "sandbox_control.h"
#include "price_spot_cache.h"
#include "price_id_parser.h"
#include "peer_catalog.h"
// Production entry point: local sandbox control is handled before server
// startup; otherwise the normal composition owns all service lifetimes. Replay
// binaries replace this entry point and do not expose the operator CLI.

#include "composition_hooks.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unistd.h>
#include <sys/stat.h>
#include <cerrno>

namespace fortis::app {
namespace {
struct Service {
  const char* id;
  const char* setting;
};

constexpr Service services[] = {
    {"prices", "FORTIS_NATIVE_PRICE_ROUTE_CANARY"},
    {"news", "FORTIS_NATIVE_NEWS_CANARY"},
    {"ai", "FORTIS_NATIVE_AI_CANARY"},
    {"networks", "FORTIS_NATIVE_NETWORK_CATALOG"},
    {"wallet", "FORTIS_NATIVE_ADDRESS_CANARY"},
    {"cross-chain", "FORTIS_NATIVE_CROSS_CHAIN_CANARY"},
    {"stocks", "FORTIS_NATIVE_ROBINHOOD_CANARY"},
    {"dash-payments", "FORTIS_NATIVE_DASHPAY_CANARY"},
    {"sandbox", "FORTIS_NATIVE_SANDBOX_CANARY"},
};

const char* service_setting(std::string_view id) {
  for (const auto& service : services)
    if (id == service.id) return service.setting;
  return nullptr;
}

// Managed preferences are keyed by stable service ID. A release can omit a
// service that was offered by a newer release and still start on rollback.
bool configure_managed_services() {
  const char* value = std::getenv("FORTIS_NODE_SERVICE_OVERRIDES");
  if (!value) return true;
  std::string_view remaining(value);
  while (!remaining.empty()) {
    const auto comma = remaining.find(',');
    const auto item = remaining.substr(0, comma);
    const auto equals = item.find('=');
    if (equals == std::string_view::npos || equals == 0 ||
        (item.substr(equals + 1) != "0" && item.substr(equals + 1) != "1")) return false;
    if (const char* setting = service_setting(item.substr(0, equals));
        setting && setenv(setting, item.back() == '1' ? "1" : "0", 1) != 0) return false;
    if (comma == std::string_view::npos) return true;
    remaining.remove_prefix(comma + 1);
    if (remaining.empty()) return false;
  }
  return true;
}

void print_usage() {
  std::puts("Usage: fortis-node [--disable-service ID | --enable-service ID]... [PORT]");
  std::puts("       fortis-node token disable PRICE_ID");
  std::puts("       fortis-node peer_catalog DISPOSABLE_DB_DIRECTORY");
  std::puts("Service IDs: prices news ai networks wallet cross-chain stocks dash-payments sandbox");
}

int disable_token(int argc, char** argv) {
  providers::ParsedPriceId parsed{};
  if (argc != 4 || std::strcmp(argv[2], "disable") != 0 ||
      !providers::ParsePriceId(argv[3], std::strlen(argv[3]), &parsed)) {
    std::fputs("Usage: fortis-node token disable PRICE_ID\n", stderr);
    return 2;
  }
  const char* directory = std::getenv("FORTIS_KV_DIR");
  if (!directory || !*directory) directory = "/data";
  char split_path[1100];
  const int length = std::snprintf(split_path, sizeof(split_path), "%s/prices-v1", directory);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(split_path)) return 2;
  const char* mode = std::getenv("FORTIS_KV_DURABILITY");
  if (mode && *mode && std::strcmp(mode, "commit-slots") != 0 && std::strcmp(mode, "rollback-marker") != 0) {
    std::fputs("Invalid FORTIS_KV_DURABILITY\n", stderr);
    return 2;
  }
  const auto durability = mode && std::strcmp(mode, "commit-slots") == 0
      ? storage::KvDurability::CommitSlots : storage::KvDurability::RollbackMarker;
  storage::KvStore primary(false, false, durability);
  storage::KvStore split;
  if (!primary.Open(directory)) {
    std::fputs("Could not exclusively open Node storage. Stop the node and check FORTIS_KV_DIR.\n", stderr);
    return 1;
  }
  struct stat info{};
  const bool has_split = stat(split_path, &info) == 0;
  if ((!has_split && errno != ENOENT) || (has_split && (!S_ISDIR(info.st_mode) || !split.Open(split_path)))) {
    std::fputs("Could not exclusively open Node storage. Stop the node and check FORTIS_KV_DIR.\n", stderr);
    return 1;
  }
  const int64_t now = base::SystemClock().NowMs();
  if (!prices::PriceSpotCache::DisableAsset(primary, parsed.source_id, now) ||
      (has_split && !prices::PriceSpotCache::DisableAsset(split, parsed.source_id, now))) {
    std::fputs("Token cleanup did not finish. Rerun this command before restarting the node.\n", stderr);
    return 1;
  }
  std::printf("Disabled %s and invalidated its cached quotes.\n", parsed.source_id);
  return 0;
}

bool configure_defaults() {
  if (std::getenv("FORTIS_CA_BUNDLE_PATH") == nullptr) {
    for (const char* path : {"/etc/ssl/certs/ca-certificates.crt", "/etc/ssl/cert.pem",
                             "/etc/pki/tls/certs/ca-bundle.crt"}) {
      if (access(path, R_OK) == 0) {
        if (setenv("FORTIS_CA_BUNDLE_PATH", path, 0) != 0) return false;
        break;
      }
    }
  }
  for (const auto& service : services)
    if (setenv(service.setting, "1", 0) != 0) return false;
  return true;
}
}  // namespace
}  // namespace fortis::app

int main(int argc, char** argv) {
  return fortis::base::FatalBoundary("main", [&] {
    if (const auto handled = fortis::operations::SandboxControlMain(argc, argv)) return *handled;
    if (argc > 1 && std::strcmp(argv[1], "token") == 0) return fortis::app::disable_token(argc, argv);
    if (argc == 3 && std::strcmp(argv[1], "peer_catalog") == 0) return fortis::app::ExportPeerCatalog(argv[2]);
    if (argc == 2 && std::strcmp(argv[1], "--help") == 0) {
      fortis::app::print_usage();
      return 0;
    }
    if (!fortis::app::configure_defaults() || !fortis::app::configure_managed_services()) {
      std::fputs("Could not initialize node service settings\n", stderr);
      return 2;
    }
    int arg = 1;
    while (arg < argc && (std::strcmp(argv[arg], "--disable-service") == 0 ||
                          std::strcmp(argv[arg], "--enable-service") == 0)) {
      const bool enable = std::strcmp(argv[arg], "--enable-service") == 0;
      const char* setting = ++arg < argc ? fortis::app::service_setting(argv[arg]) : nullptr;
      if (!setting || setenv(setting, enable ? "1" : "0", 1) != 0) {
        fortis::app::print_usage();
        return 2;
      }
      ++arg;
    }
    char* server_argv[] = {argv[0], arg < argc ? argv[arg] : nullptr, nullptr};
    if (argc - arg > 1) {
      fortis::app::print_usage();
      return 2;
    }
    fortis::app::NoCompositionHooks hooks;
    return fortis::app::ServerMain(1 + argc - arg, server_argv, hooks);
  });
}
