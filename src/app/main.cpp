#include "exception_boundary.h"
#include "sandbox_control.h"
// Production entry point: local sandbox control is handled before server
// startup; otherwise the normal composition owns all service lifetimes. Replay
// binaries replace this entry point and do not expose the operator CLI.

#include "composition_hooks.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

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

void print_usage() {
  std::puts("Usage: fortis-node [--disable-service ID | --enable-service ID]... [PORT]");
  std::puts("Service IDs: prices news ai networks wallet cross-chain stocks dash-payments sandbox");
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
    if (argc == 2 && std::strcmp(argv[1], "--help") == 0) {
      fortis::app::print_usage();
      return 0;
    }
    if (!fortis::app::configure_defaults()) {
      std::fputs("Could not initialize node service settings\n", stderr);
      return 2;
    }
    int arg = 1;
    while (arg < argc && (std::strcmp(argv[arg], "--disable-service") == 0 ||
                          std::strcmp(argv[arg], "--enable-service") == 0)) {
      const bool enable = std::strcmp(argv[arg], "--enable-service") == 0;
      const char* setting = nullptr;
      if (++arg < argc)
        for (const auto& service : fortis::app::services)
          if (std::strcmp(argv[arg], service.id) == 0) setting = service.setting;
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
