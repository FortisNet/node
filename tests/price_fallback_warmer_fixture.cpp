#include "price_spot_service.h"
#include "clock.h"
#include "price_core_ids.h"
#include "price_spot_cache.h"
#include "price_snapshot.h"
#include "token_prices_route.h"
#include "file_descriptor.h"
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include "provider_execution_coordinator.h"
#include "unit_test_support.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {
int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}
bool allow_loopback(void*, uint32_t address) { return address == 0x7f000001U; }
struct Starter final : fortis::prices::PriceSpotOwnerStarter {
  const char* port = nullptr;
  const char* ca = nullptr;
  bool Start(fortis::prices::SpotProviderOwnerStartup& target) override {
    return target.StartRedirected("localhost", port, ca, allow_loopback, nullptr);
  }
};
std::string get(fortis::http::HttpRouter& router, const char* path) {
  int sockets[2];
  assert(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
  fortis::base::FileDescriptor server(sockets[0]), peer(sockets[1]);
  const std::string request = std::string("GET ") + path + " HTTP/1.1\r\nHost: local\r\n\r\n";
  assert(send(peer.get(), request.data(), request.size(), 0) == static_cast<ssize_t>(request.size()));
  assert(!router.Dispatch(server.get(), "127.0.0.1"));
  server.reset();
  std::string response;
  char bytes[4096];
  ssize_t count;
  while ((count = recv(peer.get(), bytes, sizeof(bytes), 0)) > 0) response.append(bytes, static_cast<size_t>(count));
  assert(count == 0 && response.starts_with("HTTP/1.1 200 "));
  return response;
}

template <class Predicate>
void until(Predicate predicate, int seconds = 18) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (!predicate() && std::chrono::steady_clock::now() < end)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  assert(predicate());
}
}  // namespace
int main(int argc, char** argv) try {
  assert(argc == 4);
  using namespace fortis::prices;
  fortis::testing::TemporaryKv fixture;
  fortis::config::ProviderRuntimeConfig config{};
  config.ca_bundle_configured = true;
  snprintf(config.ca_bundle_path, sizeof(config.ca_bundle_path), "%s", argv[2]);
  config.price_snapshot_enabled = true;
  const bool selected = strcmp(argv[3], "selected") == 0;
  if (selected) {
    auto& warm = config.price_warm_coins;
    warm.configured = true;
    warm.count = 2;
    warm.offsets[1] = sizeof("ethereum");
    memcpy(warm.storage, "ethereum\0usd-coin", sizeof("ethereum\0usd-coin"));
  }
  config.split_price_store = true;
  fortis::providers::ProviderExecutionCoordinator coordinator(false);
  assert(coordinator.Start());
  Starter starter;
  starter.port = argv[1];
  starter.ca = argv[2];
  PriceSpotServiceOptions options;
  options.start_owner = &starter;
  auto made = PriceSpotService::Create(config, {fixture.kv, coordinator}, options);
  assert(made.ok());
  auto service = made.TakeValue();
  auto* cache = service.cache();
  fortis::http::HttpRouter router;
  assert(fortis::operations::RegisterTokenPricesRoutes(router, &fixture.kv));
  if (selected) {
    until([&] {
      const auto spot = cache->Lookup("usd", "usd-coin", now_ms());
      return spot.state == PriceSpotLookupState::kFresh && spot.value.price == 3.25 &&
             cache->LookupSource("ethereum", "kraken", now_ms()).value.price == 3.5;
    });
    service.Stop();
    assert(coordinator.in_flight_count() == 0 && coordinator.Stop());
    return 0;
  }
  if (strcmp(argv[3], "popular") == 0) {
    // The scheduler samples a popular coin from both providers without
    // a client asking for its spot quote.
    until(
        [&] {
          return cache->LookupSource("dogecoin", "coingecko", now_ms()).value.price == 3.25 &&
                 cache->LookupSource("dogecoin", "kraken", now_ms()).value.price == 3.5;
        },
        35);
    const auto popular = get(router, "/tokens/data/dogecoin?range=1h");
    assert(popular.find("\"source\":\"coingecko\",\"price\":3.25") != std::string::npos);
    assert(popular.find("\"source\":\"kraken\",\"price\":3.5") != std::string::npos);
    service.Stop();
    assert(coordinator.in_flight_count() == 0 && coordinator.Stop());
    puts("The backend populated both Dogecoin sources without a foreground request.");
    return 0;
  }
  auto fresh = [&](const char* id, int64_t after) {
    const auto row = cache->Lookup("usd", id, now_ms(), true);
    return row.state == PriceSpotLookupState::kFresh && row.value.as_of_ms >= after && row.value.price == 2.5 &&
           strcmp(row.value.provider, "defillama") == 0 && row.value.provider_observed_at_ms > 0;
  };
  until([&] {
    uint8_t bytes[PriceSnapshotGeneration::kCapacity];
    size_t length = 0;
    char etag[128];
    if (!service.snapshot_view()->Copy(now_ms(), bytes, sizeof(bytes), &length, etag, sizeof(etag))) return false;
    const std::string_view snapshot(reinterpret_cast<const char*>(bytes), length);
    if (snapshot.find("\"available\":6") == std::string_view::npos ||
        snapshot.find("\"stale\":true") != std::string_view::npos)
      return false;
    for (const auto* id : kPriceCoreIds) {
      const auto source = cache->LookupSource(id, "kraken", now_ms());
      if (source.state != PriceSpotLookupState::kFresh || source.value.provider_observed_at_ms <= 0 ||
          snapshot.find(std::string("\"id\":\"") + id + "\",\"price\":3.5,\"source\":\"kraken\"") ==
              std::string_view::npos)
        return false;
    }
    return true;
  });
  // The cache-only dashboard must list Kraken-backed coins and compare
  // independent source rows without changing the published snapshot shape.
  const int64_t received = now_ms();
  PriceSpotQuoteInput aggregate{"bitcoin", 3.25, 0, 0, false, false, received, 0, received - 50};
  assert(cache->StoreSourceQuotes("coingecko", &aggregate, 1, received));
  assert(get(router, "/tokens").find("Price sources") != std::string::npos);
  assert(get(router, "/tokens/data").find("\"id\":\"bitcoin\"") != std::string::npos);
  const auto detail = get(router, "/tokens/data/bitcoin?range=1h");
  assert(detail.find("\"source\":\"coingecko\",\"price\":3.25") != std::string::npos);
  assert(detail.find("\"source\":\"kraken\",\"price\":3.5") != std::string::npos);
  const std::string_view contract = "eip155:1:erc20:0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48";
  std::atomic<unsigned> callbacks{0};
  const auto submitted = service.route_context()->owner->Submit(
      &contract, 1, "usd", SpotProviderOwnerFormat::kJson, fortis::base::SystemClock().MonotonicMs() + 10000,
      [](void* raw, const SpotProviderOwnerResult& result) {
        assert(result.status == SpotProviderOwnerResultStatus::kComplete);
        static_cast<std::atomic<unsigned>*>(raw)->fetch_add(1);
      },
      &callbacks);
  assert(submitted.ticket());
  until([&] { return callbacks.load() == 1 && fresh(contract.data(), 1); });
  // Advance the contract entry toward expiry without more foreground demand.
  const int64_t threshold = now_ms();
  const PriceSpotQuoteInput aged{contract.data(), 1, 0, 0, false, false, threshold - 15000, 0};
  assert(cache->StoreProviderBatch("usd", "defillama", &aged, 1, nullptr, 0, true, threshold - 15000) ==
         PriceSpotStoreStatus::kStored);
  until([&] { return fresh(contract.data(), threshold); });
  service.Stop();
  assert(coordinator.in_flight_count() == 0 && coordinator.Stop());
  puts(
      "Kraken kept the six-coin snapshot fresh while CoinGecko returned HTTP 503, and the dashboard served independent "
      "source samples.");
} catch (...) {
  fputs("Price fallback warmer fixture failed with an exception.\n", stderr);
  return 1;
}
