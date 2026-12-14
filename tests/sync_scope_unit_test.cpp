#include "address_store.h"
#include "fake_seams.h"
#include "device_auth.h"
#include "kv_runtime.h"
#include "proto_wire.h"
#include "sync_route.h"
#include "sync_scope.h"
#include "unit_test_support.h"

#include <atomic>
#include <ctime>
#include <thread>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>
#include <new>
#include <utility>

namespace {
thread_local std::size_t fail_array_bytes = 0;
struct ArrayFailure {
  explicit ArrayFailure(std::size_t bytes) : previous(std::exchange(fail_array_bytes, bytes)) {}
  ~ArrayFailure() { fail_array_bytes = previous; }
  std::size_t previous;
};
}

// Isolated test-binary replacement: real nothrow storage failure, no production
// allocation switch. Other threads and other allocation sizes are unchanged.
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
  if (fail_array_bytes && bytes == fail_array_bytes) return nullptr;
  try { return ::operator new[](bytes); }
  catch (...) { return nullptr; }
}
void operator delete[](void* pointer, const std::nothrow_t&) noexcept {
  ::operator delete[](pointer);
}

namespace {
namespace address = fortis::wallet::address;
namespace sync = fortis::wallet::sync;
namespace tj = fortis::codec::tj;
namespace testing = fortis::testing;
using testing::Require;
constexpr int64_t kNow = 1'800'000'000'000LL;
constexpr char kDevice[] = "01ARZ3NDEKTSV4RRFFQ69G0000";
constexpr char kOtherDevice[] = "01ARZ3NDEKTSV4RRFFQ69G0001";

struct Fixture {
  testing::TemporaryKv database;
  testing::ManualClock clock{kNow};
  address::Store store{&database.kv};
  sync::Scope scope;
  address::Account first, second;

  Fixture() {
    Require(store.Touch("eth-mainnet", "account:first", clock.NowMs(), &first), "create first account");
    Require(store.Touch("bitcoin", "account:second", clock.NowMs(), &second), "create second account");
    Require(scope.Start(&store), "start scope");
  }

  void Watch(const char* device, const char* topic, const char* account, int64_t expiry) {
    testing::JsonArena arena;
    Require(store.WriteWatch(device, topic, account, expiry, clock.NowMs(), arena.get()), "write watch");
  }

  std::vector<std::string> Accounts(const char* device = kDevice) {
    testing::JsonArena arena;
    sync::ScopeAccount* accounts = nullptr;
    size_t count = 0;
    Require(scope.Accounts(device, clock.NowMs(), arena.get(), &accounts, &count), "resolve scope");
    std::vector<std::string> result;
    for (size_t i = 0; i < count; ++i) result.emplace_back(accounts[i].id);
    return result;
  }
};

void account_resolution_and_isolation() {
  Fixture fixture;
  const int64_t expires = kNow + 3600000;
  fixture.Watch(kDevice, "portfolio:first", fixture.first.id, expires);
  fixture.Watch(kDevice, "address:eth-mainnet:account:first", nullptr, expires);
  fixture.Watch(kDevice, "address:bitcoin:account:second", nullptr, expires);
  fixture.Watch(kDevice, "address:missing:account", nullptr, expires);
  fixture.Watch(kDevice, "unrelated:topic", nullptr, expires);
  fixture.Watch(kOtherDevice, "portfolio:second", fixture.second.id, expires);
  const auto accounts = fixture.Accounts();
  Require(accounts.size() == 2, "portfolio and address topics deduplicate the same account");
  Require((accounts[0] == fixture.first.id || accounts[1] == fixture.first.id) &&
              (accounts[0] == fixture.second.id || accounts[1] == fixture.second.id), "colons in addresses survive topic splitting");
  const auto other = fixture.Accounts(kOtherDevice);
  Require(other.size() == 1 && other[0] == fixture.second.id, "one device never inherits another device's cached accounts");
  Require(fixture.Accounts("unwatched-device").empty(), "existing accounts are private without watches");
}

void cache_expiry_and_topic_invalidation() {
  Fixture fixture;
  const int64_t expires = kNow + 3600000;
  Require(fixture.Accounts().empty(), "initial scope empty");
  fixture.Watch(kDevice, "portfolio:first", fixture.first.id, expires);
  Require(fixture.Accounts().size() == 1, "empty result is not cached");
  fixture.Watch(kDevice, "portfolio:second", fixture.second.id, expires);
  fixture.clock.Advance(sync::kScopeCacheMs - 1);
  Require(fixture.Accounts().size() == 1, "plain repository write retains non-empty scope until expiry");
  fixture.clock.Advance(1);
  Require(fixture.Accounts().size() == 2, "four-minute cache expires at exact boundary");

  Fixture listener;
  listener.Watch(kDevice, "portfolio:first", listener.first.id, expires);
  Require(listener.Accounts().size() == 1, "prime listener case");
  testing::JsonArena arena;
  Require(listener.store.RememberTopic(kDevice, "address:bitcoin:account:second", listener.clock.NowMs(), arena.get()),
          "write topic through service API");
  Require(listener.Accounts().size() == 2, "topic listener invalidates scope immediately without advancing clock");
}

double expiry_of(address::Store& store, const char* topic, int64_t now) {
  testing::JsonArena arena;
  tj::Value* rows = nullptr;
  Require(store.ListDeviceWatches(kDevice, now, arena.get(), &rows) && tj::IsArray(rows), "read watch records");
  for (uint32_t i = 0; i < rows->count; ++i) {
    if (!tj::StringEquals(tj::Get(rows->items[i], "topic"), topic)) continue;
    const auto* expires = tj::Get(rows->items[i], "expiresAt");
    Require(tj::IsNumber(expires), "watch has expiry");
    return expires->number;
  }
  throw std::runtime_error("watch missing");
}

void renewal_boundary_and_expired_watches() {
  Fixture fixture;
  constexpr char topic[] = "portfolio:first";
  const int64_t expiry = kNow + sync::kWatchRenewBeforeMs + 1;
  fixture.Watch(kDevice, topic, fixture.first.id, expiry);
  fixture.Watch(kDevice, "expired", fixture.second.id, kNow);
  Require(fixture.Accounts().size() == 1, "expired watch cannot grant an account");
  Require(expiry_of(fixture.store, topic, kNow) == expiry, "watch outside five-minute margin is not renewed");
  fixture.clock.Advance(1);
  fixture.scope.Invalidate(kDevice);
  Require(fixture.Accounts().size() == 1, "renewal preserves authorized scope");
  Require(expiry_of(fixture.store, topic, fixture.clock.NowMs()) == fixture.clock.NowMs() + 15 * 60000,
          "watch at renewal boundary receives a full fifteen-minute lease");
}

void concurrent_cache_invalidation() {
  Fixture fixture;
  fixture.Watch(kDevice, "portfolio:first", fixture.first.id, kNow + 3600000);
  fixture.Watch(kDevice, "portfolio:second", fixture.second.id, kNow + 3600000);
  Require(fixture.Accounts().size() == 2, "prime shared account scope");
  std::atomic<bool> valid{true};
  auto read = [&] {
    for (unsigned i = 0; i < 256; ++i) {
      testing::JsonArena arena;
      sync::ScopeAccount* rows = nullptr;
      size_t count = 0;
      if (!fixture.scope.Accounts(kDevice, kNow, arena.get(), &rows, &count) || count != 2) {
        valid = false;
        return;
      }
      if (i % 8 == 0) fixture.scope.Invalidate(kDevice);
      const unsigned first = strcmp(rows[0].id, fixture.first.id) == 0 ? 0 : 1;
      if (strcmp(rows[first].id, fixture.first.id) != 0 || strcmp(rows[first].address, "account:first") != 0 ||
          strcmp(rows[1 - first].id, fixture.second.id) != 0 || strcmp(rows[1 - first].address, "account:second") != 0)
        valid = false;
    }
  };
  std::thread other(read);
  read();
  other.join();
  Require(valid.load(), "concurrent invalidations preserve complete request-owned account rows");
}

void ownership_failure_and_lifecycle() {
  Fixture fixture;
  fixture.Watch(kDevice, "portfolio:first", fixture.first.id, kNow + 3600000);
  {
    testing::JsonArena first_arena;
    sync::ScopeAccount* accounts = nullptr;
    size_t count = 0;
    Require(fixture.scope.Accounts(kDevice, kNow, first_arena.get(), &accounts, &count) && count == 1,
            "prime cached blob from temporary arena");
  }
  testing::JsonArena copied;
  sync::ScopeAccount* accounts = nullptr;
  size_t count = 0;
  Require(fixture.scope.Accounts(kDevice, kNow, copied.get(), &accounts, &count) && count == 1, "hit outlives first arena");
  fixture.scope.Invalidate(kDevice);
  Require(!strcmp(accounts[0].id, fixture.first.id) && !strcmp(accounts[0].address, "account:first"),
          "returned rows outlive invalidation of internal cached blob");
  Require(fixture.Accounts().size() == 1, "re-prime scope");
  uint8_t bytes[1];
  tj::Arena tiny{bytes, sizeof(bytes), 0, true};
  sync::ScopeAccount* failed = accounts;
  size_t failed_count = 99;
  Require(!fixture.scope.Accounts(kDevice, kNow, tiny, &failed, &failed_count) && !failed && !failed_count,
          "arena exhaustion yields no partial authorization result");
  Require(fixture.Accounts().size() == 1, "failed copy does not poison cached scope");
  Require(!fixture.scope.Start(&fixture.store), "double start refused");
  fixture.scope.Stop();
  fixture.scope.Stop();
  Require(!fixture.scope.Accounts(kDevice, kNow, copied.get(), &failed, &failed_count), "stopped scope refuses reads");
  Require(!fixture.scope.Start(nullptr) && fixture.scope.Start(&fixture.store), "scope can be restarted with a valid store");
  Require(fixture.Accounts().size() == 1, "restart resolves durable watches");
}

void account_scratch_exhaustion() {
  Fixture fixture;
  address::Account output{};
  snprintf(output.id, sizeof(output.id), "%s", "unchanged");
  for (const auto bytes : {72U * 1024, 86U * 1024}) {
    const ArrayFailure failure(bytes);
    Require(fixture.store.Find("eth-mainnet", "account:first", kNow, &output) == address::ReadStatus::kError,
            "both outer and nested account scratch failure are explicit errors");
    Require(!strcmp(output.id, "unchanged"), "failed lookup publishes no partial account");
  }
  {
    const ArrayFailure failure(86 * 1024);
    Require(fixture.store.ById(fixture.first.id, kNow, &output) == address::ReadStatus::kError,
            "direct account scratch failure is an explicit error");
  }
  Require(fixture.store.Find("eth-mainnet", "account:first", kNow, &output) == address::ReadStatus::kFound &&
              !strcmp(output.id, fixture.first.id), "subsequent lookup retains acknowledged account");
}

std::string sync_response(fortis::http::HttpRouter& router, const char* token, const std::string& cursor,
                          bool protobuf) {
  std::string body;
  const char* media_type = "application/json";
  if (protobuf) {
    Require(cursor.size() < 128, "single-byte cursor length in the wire fixture");
    body = {static_cast<char>(0x0a), static_cast<char>(cursor.size())};
    body += cursor;
    // SyncRequest: models (field 3) and limit (field 4).
    body += "\x1a\x08" "transfer" "\x20\x01";
    media_type = "application/protobuf";
  } else {
    body = "{\"cursor\":\"" + cursor + "\",\"models\":[\"transfer\"],\"limit\":1}";
  }
  const std::string request = std::string("POST /v1/sync HTTP/1.1\r\nHost: localhost\r\nAuthorization: Bearer ") +
      token + "\r\nContent-Type: " + media_type + "\r\nAccept: " + media_type +
      "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  int pair[2];
  Require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "open HTTP socketpair");
  const auto sent = send(pair[1], request.data(), request.size(), 0);
  shutdown(pair[1], SHUT_WR);
  router.Dispatch(pair[0], "127.0.0.1");
  close(pair[0]);
  std::string response;
  char buffer[2048];
  ssize_t count;
  while ((count = recv(pair[1], buffer, sizeof(buffer), 0)) > 0)
    response.append(buffer, static_cast<size_t>(count));
  close(pair[1]);
  Require(sent == static_cast<ssize_t>(request.size()) && count == 0, "complete HTTP exchange");
  return response;
}

std::string expect_sync_page(const std::string& response, bool protobuf, std::string_view event) {
  Require(response.starts_with("HTTP/1.1 200 ") && response.contains("private, no-store"), "private sync success");
  const auto separator = response.find("\r\n\r\n");
  Require(separator != std::string::npos, "separate sync headers and body");
  const auto payload = std::string_view(response).substr(separator + 4);
  const auto* bytes = reinterpret_cast<const uint8_t*>(payload.data());
  if (!protobuf) {
    testing::JsonArena arena;
    const auto* root = tj::Parse(arena.get(), bytes, payload.size());
    const auto* rows = tj::Get(root, "changes");
    Require(tj::IsArray(rows) && rows->count == 1, "exactly one JSON change");
    const auto* id = tj::Get(tj::Get(rows->items[0], "key"), "id");
    const auto* cursor = tj::Get(root, "cursor");
    Require(tj::IsString(id) && std::string_view(id->text, id->length) == event, "authorized JSON change");
    Require(tj::IsString(cursor), "JSON cursor");
    return {cursor->text, cursor->length};
  }
  Require(std::string_view(response).substr(0, separator).contains("application/protobuf"), "protobuf content type");
  fortis::codec::proto_wire::Reader reader(bytes, payload.size());
  std::string cursor;
  size_t changes = 0;
  while (reader.pos() < payload.size()) {
    uint32_t field = 0, wire = 0;
    Require(reader.Tag(&field, &wire), "protobuf tag");
    if (field == 2 || field == 7) {
      const uint8_t* data = nullptr;
      size_t length = 0;
      Require(wire == 2 && reader.String(&data, &length), "protobuf length-delimited field");
      const std::string_view text(reinterpret_cast<const char*>(data), length);
      if (field == 2) cursor = text;
      else {
        ++changes;
        Require(text.contains(event), "authorized protobuf change");
      }
    } else {
      Require(reader.Skip(wire, field), "protobuf envelope field");
    }
  }
  Require(!cursor.empty() && changes == 1, "one protobuf change and cursor");
  return cursor;
}

void sync_route_rechecks_scope_between_pages() {
  testing::TemporaryDirectory auth_directory;
  fortis::storage::RuntimeKvSetDirectory(auth_directory.path());
  auto* auth_kv = fortis::storage::RuntimeKvStore();
  Require(auth_kv != nullptr, "open runtime authentication store");
  fortis::auth::DeviceAuthStore auth(auth_kv);
  const auto now = static_cast<int64_t>(time(nullptr)) * 1000;
  fortis::auth::DeviceCredentials device_a{}, device_b{};
  Require(auth.EnrollDevelopment(fortis::auth::DevicePlatform::Android, "test", 4, now, 600000, &device_a) &&
              auth.EnrollDevelopment(fortis::auth::DevicePlatform::Ios, "test", 4, now, 600000, &device_b),
          "enroll two independent devices");

  for (bool protobuf : {false, true}) {
    testing::TemporaryKv database;
    testing::ManualClock clock(kNow);
    address::Store store(&database.kv);
    sync::Route route;
    fortis::http::HttpRouter router;
    Require(route.Start(&database.kv, &store, false, &clock) && route.Register(router), "start real sync route");
    address::Account first{}, shared{}, other{};
    Require(store.Touch("eth-mainnet", "first", kNow, &first) &&
                store.Touch("eth-mainnet", "shared", kNow, &shared) &&
                store.Touch("eth-mainnet", "other", kNow, &other),
            "seed accounts");
    const auto watch = [&](const char* device, const char* topic, const char* account) {
      testing::JsonArena arena;
      Require(store.Remember(device, account, "eth-mainnet", topic, nullptr, 0, kNow, arena.get()), "write watch");
    };
    watch(device_a.id, "first", first.id);
    watch(device_a.id, "shared", shared.id);
    watch(device_b.id, "shared", shared.id);
    watch(device_b.id, "other", other.id);
    const auto append = [&](const char* account, const char* id) {
      testing::JsonArena arena;
      const std::string json = std::string(R"([{"entityKey":{"id":")") + id +
          R"("},"operation":"upsert","fields":{},"changedAt":1800000000000}])";
      const auto* rows = tj::Parse(arena.get(), reinterpret_cast<const uint8_t*>(json.data()), json.size());
      char head[32];
      Require(store.AppendSyncEvents(account, rows, kNow, true, arena.get(), head), "append durable sync event");
    };
    append(first.id, "first-owned");
    append(shared.id, "shared-event");
    append(other.id, "other-owned");
    append(first.id, "later-owned");

    char start[sync::kCursorTextBytes];
    sync::FormatCursor("00000000000000000000", kNow, start);
    const auto a_cursor = expect_sync_page(sync_response(router, device_a.token, start, protobuf), protobuf, "first-owned");
    const auto b_cursor = expect_sync_page(sync_response(router, device_b.token, start, protobuf), protobuf, "shared-event");
    Require(expect_sync_page(sync_response(router, device_b.token, a_cursor, protobuf), protobuf, "shared-event") ==
                b_cursor,
            "another device's cursor still uses the caller's scope");
    // Replacing this portfolio watch withdraws access to its previous account
    // and invalidates the warm scope while device B retains its own watch.
    watch(device_a.id, "shared", first.id);
    expect_sync_page(sync_response(router, device_a.token, a_cursor, protobuf), protobuf, "later-owned");
    expect_sync_page(sync_response(router, device_b.token, b_cursor, protobuf), protobuf, "other-owned");

    const fortis::storage::KvMutation invalid{"sync2/meta/head", "invalid", 7, 0, false};
    Require(database.kv.Write(&invalid, 1), "inject a journal read failure");
    const auto failure = sync_response(router, device_a.token, a_cursor, protobuf);
    Require(failure.starts_with("HTTP/1.1 500 ") && failure.ends_with(R"({"error":"INTERNAL"})") &&
                failure.contains("Content-Type: application/json") && failure.contains("x-rate-limit-cost: 1"),
            "journal read failure returns the same charged JSON error for both representations");
  }
  auth_kv->Close();
}

}  // namespace

int main() {
  testing::UnitSuite suite;
  suite.Run("account resolution/isolation", account_resolution_and_isolation);
  suite.Run("cache boundary/invalidation", cache_expiry_and_topic_invalidation);
  suite.Run("watch renewal boundary", renewal_boundary_and_expired_watches);
  suite.Run("concurrent cache invalidation", concurrent_cache_invalidation);
  suite.Run("arena ownership/failure/lifecycle", ownership_failure_and_lifecycle);
  suite.Run("account scratch exhaustion", account_scratch_exhaustion);
  suite.Run("sync HTTP scope changes and journal failure", sync_route_rechecks_scope_between_pages);
  return suite.Finish("sync_scope_unit_test");
}
