#pragma once

#include "clock.h"
#include "http_server.h"
#include "sync_journal.h"
#include "sync_scope.h"
#include "threading.h"

#include <stddef.h>
#include <stdint.h>

namespace fortis::storage { class KvStore; }
namespace fortis::wallet::address { class Store; }

// POST /v1/sync (the TypeScript sync route and SyncFacet): one device-scoped
// page of
// transfer changes from the durable journal, JSON or protobuf both ways,
// answered `private, no-store` and never cached. The request is a read: the
// server keeps no per-device cursor (the app checkpoints the opaque cursor
// after applying a batch). Served on the HTTP worker (KV reads only, no
// provider work), with per-request memory: an arena of at most
// kSyncArenaBytes (request strings, the scope, one parsed event at a time)
// and a response of at most kSyncResponseBytes, the router's inline capture
// bound. A page that would pass it ends early with hasMore and the cursor at
// its last event (the source answers the whole page; the app pages on
// hasMore either way).
//
// Composed by AddressService behind FORTIS_NATIVE_ADDRESS_CANARY=1: the
// journal and watches it reads are that service's store. The full contract
// (check order, parsers including form bodies, validation, paging, wire
// formats, isolation, persistence and native differences) is the comment
// on Route::Serve in sync_route.cpp.
namespace fortis::wallet::sync {

constexpr size_t kSyncArenaBytes = 8 * 1024 * 1024;
constexpr size_t kSyncResponseBytes = 2 * 1024 * 1024;  // http_server.cpp kCapturedResponseLimit

// ---- nextPollAfterMs: the server sets the client's polling rate -----------
//
// A request with `pollHint` is told how long to wait before asking again.
// The node knows what the client cannot: whether this page carried
// anything, whether a transfer is still pending, and how busy the route is.
// A client that does not ask is answered exactly as before and keeps its own
// schedule.
//
//  - a page cut short (hasMore): 0, come straight back;
//  - a device with no watched account: kPollNoAccountsMs;
//  - a page carrying a pending transfer: kPollPendingMs;
//  - a page carrying any other change: kPollActiveMs;
//  - an empty page: kPollIdleMs.
//
// Load: when the route served more than kPollBudgetPerMinute requests in the
// previous whole minute, every non-zero interval is stretched by
// requests / budget, up to kPollMaxMs. The whole fleet slows together and
// nobody is refused.
constexpr uint32_t kPollPendingMs = 5 * 1000;
constexpr uint32_t kPollActiveMs = 15 * 1000;
constexpr uint32_t kPollIdleMs = 2 * 60 * 1000;
constexpr uint32_t kPollNoAccountsMs = 10 * 60 * 1000;
constexpr uint32_t kPollMaxMs = 10 * 60 * 1000;
constexpr uint32_t kPollBudgetPerMinute = 1200;

struct PollInputs {
  bool has_more = false;
  bool pending = false;
  size_t changes = 0;
  size_t accounts = 0;
  uint32_t requests_last_minute = 0;
};

constexpr uint32_t NextPollAfterMs(const PollInputs& in) {
  if (in.has_more) return 0;
  const uint32_t base = !in.accounts ? kPollNoAccountsMs
                        : in.pending ? kPollPendingMs
                        : in.changes ? kPollActiveMs
                                     : kPollIdleMs;
  if (in.requests_last_minute <= kPollBudgetPerMinute) return base;
  const uint64_t stretched = static_cast<uint64_t>(base) * in.requests_last_minute / kPollBudgetPerMinute;
  return stretched > kPollMaxMs ? kPollMaxMs : static_cast<uint32_t>(stretched);
}

class Route {
 public:
  Route() = default;
  ~Route();
  Route(const Route&) = delete;
  Route& operator=(const Route&) = delete;

  // `clock` (NowMs) is the wall clock in production (a test clock in test
  // binaries); it must outlive the route.
  bool Start(const storage::KvStore* kv, address::Store* store, bool attestation_required, base::Clock* clock);
  void Stop();
  bool Register(http::HttpRouter& router);

 private:
  static void Handle(int client, const http::HttpRequest& request, bool head, void* context);
  void Serve(int client, const http::HttpRequest& request);

  // Counts this request and returns how many the previous whole minute
  // held. Process memory: zero after a restart.
  uint32_t CountRequest(int64_t now_ms);

  const storage::KvStore* kv_ = nullptr;
  Scope scope_;
  base::Mutex rate_mutex_;
  int64_t rate_minute_ = 0;
  uint32_t rate_current_ = 0;
  uint32_t rate_previous_ = 0;
  bool attestation_required_ = false;
  base::Clock* clock_ = nullptr;
  bool started_ = false;
};

}  // namespace fortis::wallet::sync
