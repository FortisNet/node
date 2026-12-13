#include "error_board.h"
#include "exception_boundary.h"
// The composition root. ServerMain() loads the startup configuration, hands
// each module its slice (module_configs.h), starts the enabled planes
// (service_wiring.h), binds the public listener, registers every route and
// serves until SIGINT/SIGTERM, then stops everything in reverse order. What
// another composition adds enters only through CompositionHooks
// (composition_hooks.h); the production entry point (main.cpp) adds nothing.

#include "api_telemetry.h"
#include "log.h"
#include "app_support.h"
#include "application.h"
#include "cache_explorer_route.h"
#include "composition_hooks.h"
#include "data_backup.h"
#include "device_enrollment.h"
#include "device_auth.h"
#include "http_listener.h"
#include "https_listener.h"
#include "http_server.h"
#include "kv_runtime.h"
#include "kv_store.h"
#include "module_configs.h"
#include "native_config.h"
#include "network_preview_route.h"
#include "network_registry.h"
#include "network_route.h"
#include "operations_routes.h"
#include "release_routes.h"
#include "outbound_https.h"
#include "play_integrity_enrollment.h"
#include "price_snapshot.h"
#include "price_spot_cache.h"
#include "probe_routes.h"
#include "service_wiring.h"
#include "shutdown_signal.h"
#include "stdlib_check.h"
#include "token_prices_route.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#include <new>

namespace fortis::app {

namespace {

// The public router (~7 KiB of route and metrics tables) and the response
// handoff (16 pending slots, ~13 KiB) live here to leave room on the 64 KiB
// Unikraft boot stack. The handoff has a destructor, and the guest link has
// no __dso_handle to register a global one, so it is placement-constructed
// into this storage by ServerMain(). A scoped standard owner destroys it
// on every exit path without deallocating the static storage.
http::HttpRouter g_public_router;
alignas(http::HttpResponseHandoff) unsigned char g_response_handoff_storage[sizeof(http::HttpResponseHandoff)];

static_assert(config::kHttpsMaxConnectionsDefault == HttpsLimits{}.max_connections &&
                  config::kHttpsMaxConnectionsPerAddressDefault == HttpsLimits{}.max_connections_per_address &&
                  config::kHttpsMaxConnectionsMin == HttpsLimits::kMinConnections &&
                  config::kHttpsMaxConnectionsHardMax == HttpsLimits::kMaxConnections &&
                  config::kHttpsMaxConnectionsHardMax == kPendingConnectionHardMax &&
                  config::kHttpsKeepAliveIdleSecondsDefault == HttpsLimits{}.keep_alive_idle_seconds &&
                  config::kHttpsKeepAliveIdleSecondsMin == HttpsLimits::kMinKeepAliveIdleSeconds &&
                  config::kHttpsKeepAliveIdleSecondsMax == HttpsLimits::kMaxKeepAliveIdleSeconds &&
                  config::kHttpWorkersMin == kHttpWorkerCount && config::kHttpWorkersHardMax == kHttpWorkerHardMax,
              "The configuration bounds must match the listener's");

// Descriptors the process needs besides client connections: listeners, store
// files, provider sockets, pipes and the standard streams.
constexpr rlim_t kDescriptorReserve = 256;

// A connection ceiling above the default needs that many descriptors. Raise
// the soft limit to cover it when the hard limit allows; otherwise refuse to
// start, because the node would run out of descriptors far below the ceiling
// the operator asked for. The default ceiling changes nothing here.
bool ReserveDescriptors(uint32_t max_connections) {
  if (max_connections <= config::kHttpsMaxConnectionsDefault) return true;
  const rlim_t needed = static_cast<rlim_t>(max_connections) + kDescriptorReserve;
  rlimit limit{};
  if (getrlimit(RLIMIT_NOFILE, &limit) != 0) {
    fortis::base::LogErrno(fortis::base::LogLevel::kError, "app", "getrlimit", errno);
    return false;
  }
  if (limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur >= needed) return true;
  const rlim_t previous = limit.rlim_cur;
  limit.rlim_cur = limit.rlim_max == RLIM_INFINITY || limit.rlim_max >= needed ? needed : limit.rlim_max;
  if (limit.rlim_cur >= needed && setrlimit(RLIMIT_NOFILE, &limit) == 0) {
    fortis::base::LogInfo("app", "Raised the open file limit from %llu to %llu for %u connections",
                          static_cast<unsigned long long>(previous), static_cast<unsigned long long>(needed),
                          max_connections);
    return true;
  }
  fortis::base::LogError("app",
                         "FORTIS_HTTPS_MAX_CONNECTIONS=%u needs an open file limit of %llu; the hard limit is %llu",
                         max_connections, static_cast<unsigned long long>(needed),
                         static_cast<unsigned long long>(limit.rlim_max));
  return false;
}

// End the object lifetime; its destructor stops the writers idempotently.
struct HandoffStorageDeleter {
  void operator()(http::HttpResponseHandoff* handoff) const noexcept { std::destroy_at(handoff); }
};
class NativeShutdown final : public ShutdownActions {
 public:
  NativeShutdown(int listener, HttpWorkerPool& workers, Planes& owners,
      CompositionHooks& hooks, http::HttpResponseHandoff& handoff, operations::ErrorBoard& errors)
      : listener_(listener), workers_(workers), owners_(owners), hooks_(hooks), handoff_(handoff), errors_(errors) {}
  HealthListener* health = nullptr;
  void Execute(ShutdownStage stage) override {
    switch (stage) {
      case ShutdownStage::Listener: close(listener_); break;
      case ShutdownStage::MarkShutdown: app::MarkShutdown(); break;
      case ShutdownStage::Health: if (health) health->Stop(); break;
      case ShutdownStage::Workers: app::StopHttpWorkers(&workers_); break;
      case ShutdownStage::Sampler: operations::StopOperationsHistorySampler(); break;
      case ShutdownStage::Attestation: auth::StopPlayIntegrityRuntime(); break;
      case ShutdownStage::Sweepers: app::StopSweepers(owners_); break;
      case ShutdownStage::Owners: owners_.StopOwners(); break;
      case ShutdownStage::Coordinator: owners_.StopCoordinator(); break;
      case ShutdownStage::Hooks: hooks_.Stop(); break;
      case ShutdownStage::Handoff: handoff_.Stop(); break;
      case ShutdownStage::Store:
        if (!errors_.Flush()) base::LogError("operations", "Node errors could not be flushed before shutdown");
        if (auto* store = storage::RuntimeKvStoreIfOpen()) store->Close();
        break;
    }
  }
 private:
  int listener_;
  HttpWorkerPool& workers_;
  Planes& owners_;
  CompositionHooks& hooks_;
  http::HttpResponseHandoff& handoff_;
  operations::ErrorBoard& errors_;
};

// The native configuration is ~16 KiB and is used for the process lifetime.
// Keeping it off the boot stack leaves room for TLS and JSON startup parsing.
// So are the per-module slices built from it.
config::NativeConfig g_native_config;
app::ModuleConfigs g_module_configs;

// Loads and validates the startup configuration and the outbound TLS state.
// False after printing why (the process exits 2).
bool load_startup_config(config::NativeConfig& config) {
#ifdef FORTIS_WITHOUT_WIREGUARD
  if (const char* helper = config::ProcessEnvironment(nullptr, "FORTIS_WIREGUARD_SOCKET");
      helper && *helper) {
    fortis::base::LogError("app", "Legacy VPN helper configured on an incompatible node build");
    return false;
  }
#endif
  char config_error[256]{};
  if (!LoadNativeConfig(config::ProcessEnvironment, nullptr, &config, config_error,
                        sizeof(config_error))) {
    fortis::base::LogError("app", "%s", config_error);
    return false;
  }
  // From here on only lines at or above FORTIS_LOG_LEVEL are written.
  fortis::base::SetLogThreshold(config.log_level);
  auth::ConfigureAndroidAttestation(config.android_attestation_required);
  auth::ConfigureAppleAttestation(config.apple_attestation_required);
  auth::ConfigureDesktopAttestation(config.desktop_attestation_required);
  if (!http::OutboundHttpsInitialize()) {
    fortis::base::LogError("app", "Failed to initialize outbound TLS crypto state");
    return false;
  }
  if (config.ca_bundle_configured && !http::OutboundHttpsValidateCaBundle(config.ca_bundle_path)) {
    fortis::base::LogError("app", "Invalid CA bundle configured by FORTIS_CA_BUNDLE_PATH");
    return false;
  }
  // Required-mode Android enrollment (FORTIS_PLAY_INTEGRITY_*): parsed and
  // its Google client initialized (credential file, CA, policy) once, here,
  // before any route is registered or worker started. A supplied but invalid
  // configuration stops the server; an absent one leaves Android enrollment
  // answering ATTESTATION_REQUIRED. The client lives until
  // StopPlayIntegrityRuntime after the HTTP workers are joined; the error
  // exits below leave it to process teardown.
  if (config.android_attestation_required) {
    fortis::auth::PlayIntegrityRuntimeConfig play_config;
    char play_error[512]{};
    if (!fortis::auth::LoadPlayIntegrityConfig(config::ProcessEnvironment, nullptr,
                                         config.ca_bundle_configured ? config.ca_bundle_path
                                                                     : nullptr,
                                         &play_config, play_error, sizeof(play_error)) ||
        !fortis::auth::StartPlayIntegrityRuntime(play_config, play_error, sizeof(play_error))) {
      fortis::base::LogError("app", "%s", play_error);
      return false;
    }
    if (play_config.configured)
      fortis::base::LogInfo("app", "Play Integrity Android enrollment: configured (%zu release certificate "
              "digest(s), minimum versionCode %lld)", play_config.certificate_count,
              static_cast<long long>(play_config.min_version_code));
    else if (config.attestation_required)
      fortis::base::LogWarn("app", "Play Integrity Android enrollment: not configured; required-mode "
              "Android enrollment answers ATTESTATION_REQUIRED");
  }
  return true;
}

// The operator surface: the root pages, /statusz and its sampler inputs,
// the price snapshot and memory-hit gauges.
void wire_operations(operations::OperationsRouteContext& operations, operations::ApiTelemetry& telemetry,
                     app::Planes& planes, const config::NativeConfig& config, uint64_t process_started_ms) {
  operations.telemetry = &telemetry;
  operations.ai_config = &g_module_configs.ai;
  operations.services = {planes.price.has_value(), planes.news.has_value(),
                         planes.address.has_value(), planes.ai.has_value(),
                         planes.cross_chain.has_value(), planes.robinhood.has_value(),
                         planes.dashpay.has_value(), config.network_catalog_enabled,
                         planes.sandbox.has_value()};
  if (auto* view = planes.price ? planes.price->snapshot_view() : nullptr) {
    operations.price_snapshot_context = view;
    operations.sample_price_snapshot = [](void* context, int64_t now) {
      return static_cast<prices::PriceSnapshotView*>(context)->Status(now);
    };
  }
  operations.price_store = planes.price_kv;
  if (planes.price_kv) {
    operations.price_cache_context = planes.price ? planes.price->cache() : nullptr;
    operations.sample_price_memory_hits = [](void* context, uint64_t& all, uint64_t& contracts) {
      auto* cache = static_cast<fortis::prices::PriceSpotCache*>(context);
      all = cache->MemoryHits();
      contracts = cache->ContractMemoryHits();
    };
  }
  operations.data_directory = config.kv_dir;
#ifndef FORTIS_WITHOUT_WIREGUARD
  operations.wireguard_socket = config::ProcessEnvironment(nullptr, "FORTIS_WIREGUARD_SOCKET");
  operations.wireguard_attestation_required = config.attestation_required;
#endif
  operations.request_cache_context = &planes;
  operations.sweep_request_caches = [](void* context) {
    auto& owners = *static_cast<app::Planes*>(context);
    auth::SweepSnapshotAuthCache();
    auth::SweepPlayIntegrityRuntimeCache();
    if (owners.discovery) owners.discovery->SweepExpiredCaches();
    if (owners.history) owners.history->SweepExpiredCaches();
    if (owners.cross_chain) owners.cross_chain->SweepExpiredCaches();
    if (owners.robinhood) owners.robinhood->SweepExpiredCaches();
    if (owners.token) owners.token->SweepExpiredCaches();
  };
  operations.started_monotonic_ms = process_started_ms;
}

}  // namespace

int Application::Run(int argc, char** argv) {
  CompositionHooks& hooks = hooks_;
  // /statusz uptimeSec counts from here, like process.uptime(), not from
  // route registration after the KV store and owners have started.
  const uint64_t process_started_ms = operations::StatusMonotonicMs();
  if (argc > 2) {
    fortis::base::LogError("app", "Usage: %s [port]", argv[0]);
    return 2;
  }
  // The C++ runtime must work before anything depends on it: the allocator,
  // a standard container and a thrown-and-caught standard exception.
  if (!fortis::base::StandardLibraryUsable()) {
    fortis::base::LogError("app", "C++ runtime self-check failed");
    return 1;
  }
  config::NativeConfig& config = g_native_config;
  if (!load_startup_config(config)) return 2;
  app::BuildModuleConfigs(config, &g_module_configs);
  if (!hooks.LoadConfig()) return 2;
  const int port = argc == 2 ? app::parse_port(argv[1]) : config.port;
  if (port < 0) {
    fortis::base::LogError("app", "Invalid port");
    return 2;
  }
  fortis::storage::RuntimeKvSetDirectory(config.kv_dir, config.kv_group_commit,
                                config.kv_commit_slots ? fortis::storage::KvDurability::CommitSlots
                                                       : fortis::storage::KvDurability::RollbackMarker);
  // API telemetry outlives the router and the response handoff, whose
  // writers report reserved completions into it until they stop.
  operations::ApiTelemetry api_telemetry;
  if (!api_telemetry.Start()) {
    fortis::base::LogError("app", "Failed to allocate the API telemetry ring");
    return 2;
  }

  auto* error_store = storage::RuntimeKvStore();
  // Preserve the health/error surface when storage is unavailable. The unopened
  // fallback retains diagnostics in memory and exposes failed persistence until
  // the operator repairs storage and restarts the process.
  std::unique_ptr<storage::KvStore> unavailable_error_store;
  if (!error_store) {
    base::LogError("operations", "Failed to open node error storage");
    unavailable_error_store = std::make_unique<storage::KvStore>();
    error_store = unavailable_error_store.get();
  }
  auto errors = std::make_unique<operations::ErrorBoard>(*error_store);
  if (!errors->Load()) base::LogError("operations", "Unable to restore node error summaries");

  // Every plane's owners. Declared before the listener state, so on any
  // return they are destroyed after it; explicit exits stop the owners
  // before the coordinator they lease from.
  app::Planes planes;
  auto stop_planes = [&]() {
    planes.StopOwners();
    planes.StopCoordinator();
  };
  if (!hooks.BeforeNetworkRegistry()) return 2;
  networks::NativeNetworkRegistry network_registry;
  operations::NetworkRouteContext network_route_context{&network_registry, &config};
  // Every enabled owner starts here, before the listener binds. Any failure
  // stops whatever started, then the coordinator, and exits without serving
  // a partial surface.
  app::PlaneOptions options = app::PlaneOptionsFromConfig(config);
  options.errors = errors.get();
  ModuleComposition composition(config, g_module_configs, options, planes, hooks);
  if (!hooks.ConfigurePlanes(config, options) ||
      !composition.Start()) {
    stop_planes();
    return 2;
  }

  // The queue of admitted requests is as large as the connection ceiling,
  // and never smaller than it was before the ceiling became a setting.
  const size_t pending_capacity =
      std::max<size_t>(config.https_max_connections, app::kPendingConnectionCapacity);
  if (!ReserveDescriptors(config.https_max_connections)) {
    stop_planes();
    return 2;
  }
  app::InstallShutdownSignals();
  const int server = app::ListenOnPort(port, static_cast<int>(pending_capacity));
  if (server < 0) {
    fortis::base::LogErrno(fortis::base::LogLevel::kError, "app", "bind/listen", errno);
    stop_planes();
    return 1;
  }

  // Static storage (see g_public_router): keeps the boot stack shallow.
  http::HttpRouter& router = g_public_router;
  router.SetRouteAliasResolver(operations::CanonicalApiRoute);
  std::unique_ptr<http::HttpResponseHandoff, HandoffStorageDeleter> response_handoff_guard(
      new (g_response_handoff_storage) http::HttpResponseHandoff());
  http::HttpResponseHandoff& response_handoff = *response_handoff_guard;
  if (!response_handoff.Start()) {
    fortis::base::LogError("app", "Failed to start bounded HTTP response writers");
    close(server);
    stop_planes();
    return 1;
  }
  router.SetResponseHandoff(&response_handoff);
  if (const char* inherited = config::ProcessEnvironment(nullptr, "FORTIS_FIREWALL_AUDIT_FD")) {
    int descriptor = -1;
    const char* end = inherited + strlen(inherited);
    const auto parsed = std::from_chars(inherited, end, descriptor);
    int type = 0;
    socklen_t size = sizeof(type);
    sockaddr_storage peer{};
    socklen_t peer_size = sizeof(peer);
    if (parsed.ec == std::errc{} && parsed.ptr == end && descriptor >= 3 &&
        ::getsockopt(descriptor, SOL_SOCKET, SO_TYPE, &type, &size) == 0 && type == SOCK_DGRAM &&
        ::getpeername(descriptor, reinterpret_cast<sockaddr*>(&peer), &peer_size) == 0 && peer.ss_family == AF_UNIX &&
        ::fcntl(descriptor, F_SETFD, FD_CLOEXEC) == 0 &&
        ::fcntl(descriptor, F_SETFL, O_NONBLOCK) == 0) {
      const char* counters = config::ProcessEnvironment(nullptr, "FORTIS_FIREWALL_AUDIT_STATS");
      router.SetRequestAuditSocket(descriptor, counters && strcmp(counters, "1") == 0);
    }
  }
  router.SetCompletionDetails(operations::ApiTelemetry::OnHttpDetails, &api_telemetry);
  if (!hooks.Start(response_handoff)) {
    close(server);
    stop_planes();
    response_handoff.Stop();
    return 1;
  }

  // From here a failure stops what has started, in the shutdown order below.
  static app::HttpWorkerPool worker_pool{};
  NativeShutdown shutdown_actions(server, worker_pool, planes, hooks, response_handoff, *errors);
  ApplicationShutdown shutdown(shutdown_actions);
  auto fail = [&](const char* message) {
    if (message) fortis::base::LogError("app", "%s", message);
    shutdown.Fail();
    return 1;
  };

  app::MetricsRouteContext metrics_context{&g_module_configs.probes, &router};
  operations::OperationsRouteContext operations_context{};
  operations_context.errors = errors.get();
  operations_context.error_reports_attestation_required = config.attestation_required;
  wire_operations(operations_context, api_telemetry, planes, config,
                  process_started_ms);
  if (!hooks.ConfigureOperations(operations_context, api_telemetry))
    return fail(nullptr);
  network_route_context.planes.address = planes.address.has_value();
  network_route_context.planes.token = planes.token.has_value();
  network_route_context.planes.news = planes.news.has_value();
  network_route_context.planes.prices_spot = planes.price.has_value();
  network_route_context.planes.prices_history = planes.history.has_value();
  static const char* landing_capabilities[64][networks::kNetworkCapabilityCount]{};
  size_t landing_networks = 0;
  if (!DeriveNetworkCapabilities(network_registry, config, network_route_context.planes,
                                 landing_capabilities, 64, &landing_networks))
    return fail("Failed to derive network capabilities for landing page");
  operations_context.landing_counts = operations::LandingCountsFromCapabilities(
      network_registry, landing_capabilities, landing_networks);
  if (!RegisterOperationsRoutes(router, &operations_context) ||
      !operations::RegisterReleaseRoutes(router, config.release_status_dir) ||
      (operations_context.services.prices && !operations::RegisterTokenPricesRoutes(router, planes.price_kv)))
    return fail("Failed to register the operations routes");
  if (!hooks.RegisterOperationsRoutes(router, planes)) return fail(nullptr);
  // The catalog states what this process serves: every owner below either
  // started (and registers its routes, or the process exits) or is absent.
  if (config.network_catalog_enabled && !RegisterNetworksRoute(router, &network_route_context))
    return fail("Failed to register networks route");
  if (!app::RegisterProbeRoutes(router, &g_module_configs.probes, &g_module_configs.devices,
                                &metrics_context, hooks)) {
    fortis::base::LogError("app", "Failed to register required probe routes (capacity=%zu)",
            http::HttpRouter::kMaxRoutes);
    return fail(nullptr);
  }
  if (config.diagnostic_probes_enabled)
    fortis::base::LogWarn("app", "Diagnostic probes enabled (FORTIS_ENABLE_DIAGNOSTIC_PROBES=1); "
                    "keep this listener private");
  if ((config.network_catalog_enabled && !operations::RegisterNetworkPreviewRoutes(router, &network_registry)) ||
      !operations::RegisterCacheExplorerRoutes(router, planes.price_kv))
    return fail("Failed to register cache preview routes");
  // All plane routes register, or the process exits before any worker starts.
  if (!composition.RegisterRoutes(router, response_handoff)) {
    fortis::base::LogError("app", "Failed to register the service routes (%zu/%zu routes, %zu/%zu metrics bytes)",
        router.RouteCount(), http::HttpRouter::kMaxRoutes,
        router.PrometheusWorstCaseBytes(), http::HttpRouter::kMetricsRouteOutputBudget);
    return fail(nullptr);
  }
  // The table is fixed. tests/incoming_https_test.py reads this line to keep
  // free entries in the fullest configuration.
  fortis::base::LogInfo("app", "HTTP routes: registered=%zu capacity=%zu metrics_bytes=%zu metrics_budget=%zu",
      router.RouteCount(), http::HttpRouter::kMaxRoutes,
      router.PrometheusWorstCaseBytes(), http::HttpRouter::kMetricsRouteOutputBudget);

  uint32_t sweep_interval_ms = storage::KvExpirySweeper::kIntervalMs;
  fortis::base::Clock* sweep_clock = nullptr;
  hooks.ConfigureSweep(planes, &sweep_interval_ms, &sweep_clock);
  shutdown.SweepersStarting();
  if (!composition.StartSweepers(sweep_interval_ms, sweep_clock))
    return fail("Failed to start the KV expiry sweeper");
  worker_pool.router = &router;
  if (!app::ConfigureHttpWorkers(&worker_pool, pending_capacity, config.http_max_workers))
    return fail("Failed to size the HTTP worker pool");
  shutdown.WorkersStarting();
  const size_t started_workers = app::StartHttpWorkers(&worker_pool);
  if (started_workers != app::kHttpWorkerCount) {
    fortis::base::LogError("app", "Failed to start the HTTP worker pool (%zu/%zu)",
            started_workers, app::kHttpWorkerCount);
    return fail(nullptr);
  }
  if (!StartOperationsHistorySampler(&operations_context))
    return fail("Failed to start operations history sampler");
  shutdown.SamplerStarted();
  static app::HealthListener health;
  shutdown_actions.health = &health;
  if ((config.health_port || HttpsListener::Enabled()) &&
      (!health.router.Add("GET", "/healthz", app::HandleProbe, &g_module_configs.probes) ||
       (config.health_port && !health.Start(config.health_port))))
    return fail("Failed to start isolated health listener");
  fortis::base::LogInfo("app", "HTTP admission: workers=%zu max_workers=%u pending=%zu health_port=%u",
          started_workers, config.http_max_workers, pending_capacity, config.health_port);
  printf("fortis_node probe listening on port %d\n", port);
  fflush(stdout);

  // Ingress outlives shutdown: deferred response owners may still hold its
  // transports until the handoff writers have joined.
  std::unique_ptr<HttpsListener> https;
  AdmissionGate gate;
  if (!gate.Open()) {
    base::LogError("app", "Inherited admission gate is invalid");
    shutdown.Complete();
    return 2;
  }
  bool accept_failed = false;
  DataBackupServer data_backup;
  if (!data_backup.Start(config::ProcessEnvironment(nullptr, "FORTIS_DATA_BACKUP_FD"),
                         storage::RuntimeKvStoreIfOpen(), planes.price_kv))
    base::LogWarn("storage", "Online database backup listener is unavailable");
  if (HttpsListener::Enabled()) {
    https = std::make_unique<HttpsListener>();
    app::HttpsLimits limits;
    limits.max_connections = config.https_max_connections;
    limits.max_connections_per_address = config.https_max_connections_per_address;
    limits.keep_alive_idle_seconds = config.https_keep_alive_idle_seconds;
    if (!https->Start(server, worker_pool, health.router, limits)) {
      fortis::base::LogError("https", "Native HTTPS configuration refused");
      data_backup.Stop();
      shutdown.Complete();
      return 2;
    }
    accept_failed = !https->Run(&gate);
  } else {
    accept_failed = !app::RunAcceptLoop(server, &worker_pool, &api_telemetry, gate, response_handoff);
  }

  data_backup.Stop();
  shutdown.Complete();
  return accept_failed ? 1 : 0;
}

int ServerMain(int argc, char** argv, CompositionHooks& hooks) {
  return fortis::base::FatalBoundary("ServerMain", [&] { return Application(hooks).Run(argc, argv); });
}

}  // namespace fortis::app
