// The HTTP worker pool with real threads (src/app/http_listener.h): it grows
// under a backlog up to its maximum, stays fixed when the minimum suffices,
// retires unused workers, and stops cleanly while extra workers run. The
// rule itself is tested without threads in http_worker_scaling_test.cpp.
#include "http_listener.h"
#include "unit_test_support.h"

#include <errno.h>
#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace {
using fortis::app::HttpWorkerPool;
using fortis::app::HttpWorkerSlot;
using fortis::app::kHttpWorkerCount;
using fortis::app::kHttpWorkerHardMax;
using fortis::app::kPendingConnectionCapacity;
using fortis::app::kPendingConnectionHardMax;
using fortis::testing::Require;

// A route whose handler waits until the test opens the gate, so the test
// decides how many workers are busy.
struct Gate {
  fortis::base::Mutex mutex;
  fortis::base::ConditionVariable changed;
  bool open = false;
  std::atomic<size_t> entered{0};
  std::atomic<size_t> finished{0};

  void Open() {
    fortis::base::LockGuard lock(mutex);
    open = true;
    changed.Broadcast();
  }
};

void Hold(const fortis::http::HttpRequest&, fortis::http::HttpReply& reply, void* opaque) {
  auto& gate = *static_cast<Gate*>(opaque);
  ++gate.entered;
  {
    fortis::base::UniqueLock lock(gate.mutex);
    while (!gate.open) gate.changed.Wait(lock);
  }
  reply.Send(fortis::http::JsonResponse(200, "OK", "{}"));
  ++gate.finished;
}

template <typename Predicate>
bool Eventually(Predicate predicate, unsigned timeout_ms = 5000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return predicate();
}

struct Counts {
  size_t running = 0, busy = 0, queued = 0, exited = 0, occupied = 0;
};

// One pool with its router, and the client ends of the queued connections.
struct Fixture {
  Gate gate;
  fortis::http::HttpRouter router;
  HttpWorkerPool pool;
  std::vector<int> clients;

  Fixture(size_t max_workers, uint64_t idle_retire_ms, size_t pending_capacity = kPendingConnectionCapacity) {
    Require(router.Add("GET", "/hold", Hold, &gate), "register the held route");
    router.RunWithoutStateLock("/hold");
    pool.router = &router;
    pool.idle_retire_ms = idle_retire_ms;
    Require(fortis::app::ConfigureHttpWorkers(&pool, pending_capacity, max_workers), "configure the pool");
    Require(fortis::app::StartHttpWorkers(&pool) == kHttpWorkerCount, "start the permanent workers");
  }
  ~Fixture() {
    gate.Open();
    fortis::app::StopHttpWorkers(&pool);
    for (const int client : clients) close(client);
  }
  Fixture(const Fixture&) = delete;
  Fixture& operator=(const Fixture&) = delete;

  // Queues one complete request, as the accept loop and the reactor do.
  bool Queue() {
    int pair[2]{-1, -1};
    Require(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socket pair");
    static const char request[] = "GET /hold HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n";
    Require(send(pair[0], request, sizeof(request) - 1, 0) == static_cast<ssize_t>(sizeof(request) - 1),
            "send the request");
    clients.push_back(pair[0]);
    fortis::base::UniqueLock lock(pool.mutex);
    const bool queued = fortis::app::QueueHttpConnection(&pool, pair[1], "127.0.0.1");
    lock.Unlock();
    if (!queued) close(pair[1]);
    return queued;
  }
  Counts Read() {
    Counts counts;
    fortis::base::LockGuard lock(pool.mutex);
    counts.running = pool.running;
    counts.busy = pool.busy;
    counts.queued = pool.count;
    for (const HttpWorkerSlot slot : pool.slots) {
      if (slot == HttpWorkerSlot::Exited) ++counts.exited;
      if (slot != HttpWorkerSlot::Empty) ++counts.occupied;
    }
    return counts;
  }
};

void MinimumThatSufficesStartsNoWorker() {
  Fixture fixture(16, 60000);
  // Four requests in a row, each taken by an idle worker before the next.
  for (size_t i = 1; i <= kHttpWorkerCount; ++i) {
    Require(fixture.Queue(), "queue within the minimum");
    Require(Eventually([&] { return fixture.gate.entered == i; }), "an idle worker takes the request");
  }
  const Counts counts = fixture.Read();
  Require(counts.running == kHttpWorkerCount && counts.busy == kHttpWorkerCount && counts.occupied == kHttpWorkerCount,
          "four busy workers and no backlog start no thread");
  fixture.gate.Open();
  Require(Eventually([&] { return fixture.Read().busy == 0; }), "requests complete");
  Require(fixture.Read().running == kHttpWorkerCount, "the pool is unchanged afterwards");
}

void DefaultMaximumKeepsThePoolFixed() {
  Fixture fixture(kHttpWorkerCount, 60000);
  for (size_t i = 0; i < 12; ++i) Require(fixture.Queue(), "queue a backlog");
  Require(Eventually([&] { return fixture.gate.entered == kHttpWorkerCount; }), "the four workers are busy");
  const Counts counts = fixture.Read();
  Require(counts.running == kHttpWorkerCount && counts.occupied == kHttpWorkerCount && counts.queued == 8,
          "a backlog starts no worker when the maximum is the minimum");
}

void BacklogGrowsThePoolUpToItsMaximum() {
  Fixture fixture(6, 60000);
  for (size_t i = 0; i < 5; ++i) Require(fixture.Queue(), "queue");
  Require(Eventually([&] { return fixture.gate.entered == 5; }), "a fifth worker serves the fifth request");
  Require(fixture.Read().running == 5, "one waiting request started exactly one worker");
  for (size_t i = 0; i < 7; ++i) Require(fixture.Queue(), "queue beyond the maximum");
  Require(Eventually([&] { return fixture.gate.entered == 6; }), "the sixth worker is the last");
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const Counts counts = fixture.Read();
  Require(counts.running == 6 && counts.busy == 6 && counts.occupied == 6 && counts.queued == 6,
          "the pool stops at its maximum and the rest wait in the queue");
  fixture.gate.Open();
  Require(Eventually([&] { const Counts now = fixture.Read(); return now.busy == 0 && now.queued == 0; }),
          "every queued request is taken once workers are free");
}

void UnusedWorkersRetireAndTheirSlotsAreReused() {
  Fixture fixture(8, 100);
  for (size_t i = 0; i < 8; ++i) Require(fixture.Queue(), "queue");
  Require(Eventually([&] { return fixture.gate.entered == 8; }), "eight workers serve eight requests");
  Require(fixture.Read().running == 8, "grown to the maximum");
  fixture.gate.Open();
  Require(Eventually([&] { return fixture.Read().running == kHttpWorkerCount; }),
          "idle workers retire down to the minimum");
  Counts counts = fixture.Read();
  Require(counts.busy == 0 && counts.exited <= 1 && counts.occupied <= kHttpWorkerCount + 1,
          "retired workers are joined, except the last one to leave");
  // The pool stays at the minimum, and does not go below it.
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  Require(fixture.Read().running == kHttpWorkerCount, "the minimum never retires");
  // It grows again into the slots that were freed.
  {
    fortis::base::LockGuard lock(fixture.gate.mutex);
    fixture.gate.open = false;
  }
  for (size_t i = 0; i < 8; ++i) Require(fixture.Queue(), "queue again");
  Require(Eventually([&] { return fixture.gate.entered == 16; }), "eight workers serve the second burst");
  counts = fixture.Read();
  Require(counts.running == 8 && counts.exited == 0 && counts.occupied == 8, "freed slots are reused after a join");
}

void StopJoinsExtraWorkersAndClosesTheQueue() {
  auto fixture = std::make_unique<Fixture>(7, 60000);
  for (size_t i = 0; i < 10; ++i) Require(fixture->Queue(), "queue");
  Require(Eventually([&] { return fixture->gate.entered == 7; }), "seven workers hold requests");
  Require(fixture->Read().queued == 3, "three requests wait");
  // Stop while seven workers are busy and three requests are queued. The
  // held handlers return shortly after the stop has begun.
  std::thread release([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    fixture->gate.Open();
  });
  fortis::app::StopHttpWorkers(&fixture->pool);
  release.join();
  const Counts counts = fixture->Read();
  Require(counts.running == 0 && counts.busy == 0 && counts.queued == 0 && counts.occupied == 0,
          "every worker is joined and the queue is empty");
  Require(fixture->gate.finished == 7, "only the requests that workers held ran");
  for (const auto& worker : fixture->pool.workers) Require(!worker.started(), "no thread is left running");
  // Linux can reset a queued socket when shutdown closes it with an unread
  // request. EOF and a reset are terminal; EAGAIN would leave the client waiting.
  for (const int client : fixture->clients) {
    char bytes[512];
    ssize_t received = 0;
    do received = recv(client, bytes, sizeof(bytes), MSG_DONTWAIT);
    while (received > 0 || (received < 0 && errno == EINTR));
    Require(received == 0 || (received < 0 && errno == ECONNRESET),
            "queued and active connections are all closed");
  }
  Require(!fixture->Queue(), "a stopping pool queues nothing and starts no worker");
  // A second stop, as the shutdown path may issue, has nothing left to do.
  fortis::app::StopHttpWorkers(&fixture->pool);
  Require(fixture->Read().occupied == 0, "a repeated stop is harmless");
}

void StopJoinsWorkersThatHaveRetired() {
  Fixture fixture(8, 50);
  for (size_t i = 0; i < 8; ++i) Require(fixture.Queue(), "queue");
  Require(Eventually([&] { return fixture.gate.entered == 8; }), "grown");
  fixture.gate.Open();
  Require(Eventually([&] { return fixture.Read().running == kHttpWorkerCount; }), "retired");
  fortis::app::StopHttpWorkers(&fixture.pool);
  for (const auto& worker : fixture.pool.workers) Require(!worker.started(), "a retired thread is joined by the stop");
}

void ConfigurationBoundsAndQueueCapacity() {
  HttpWorkerPool pool;
  using fortis::app::ConfigureHttpWorkers;
  Require(pool.pending_capacity == kPendingConnectionCapacity && pool.max_workers == kHttpWorkerCount &&
              pool.pending == pool.default_pending && !pool.extended_pending,
          "an unconfigured pool has today's sizes and no allocation");
  Require(!ConfigureHttpWorkers(&pool, kPendingConnectionCapacity - 1, kHttpWorkerCount), "queue below the default");
  Require(!ConfigureHttpWorkers(&pool, kPendingConnectionHardMax + 1, kHttpWorkerCount), "queue above the hard bound");
  Require(!ConfigureHttpWorkers(&pool, kPendingConnectionCapacity, kHttpWorkerCount - 1), "workers below the minimum");
  Require(!ConfigureHttpWorkers(&pool, kPendingConnectionCapacity, kHttpWorkerHardMax + 1), "workers above the cap");
  Require(pool.pending_capacity == kPendingConnectionCapacity && pool.max_workers == kHttpWorkerCount,
          "a refused configuration changes nothing");
  Require(ConfigureHttpWorkers(&pool, kPendingConnectionCapacity, kHttpWorkerCount) && !pool.extended_pending,
          "the default configuration allocates nothing");
  Require(ConfigureHttpWorkers(&pool, kPendingConnectionHardMax, kHttpWorkerHardMax) &&
              pool.pending_capacity == kPendingConnectionHardMax && pool.max_workers == kHttpWorkerHardMax,
          "the hard bounds are accepted");
  Require(ConfigureHttpWorkers(&pool, 300, 8) && pool.pending == pool.extended_pending.get(), "a larger ring");
  // No worker runs: the queue fills to exactly the configured capacity.
  fortis::base::UniqueLock lock(pool.mutex);
  for (size_t i = 0; i < 300; ++i) Require(fortis::app::QueueHttpConnection(&pool, -1, "10.0.0.1"), "room");
  Require(!fortis::app::QueueHttpConnection(&pool, -1, "10.0.0.1"), "a full queue refuses");
  Require(pool.running == 0, "a pool that was never started starts no worker");
  lock.Unlock();
  Require(!ConfigureHttpWorkers(&pool, kPendingConnectionCapacity, kHttpWorkerCount), "not while requests are queued");
  lock.Lock();
  pool.head = pool.count = 0;
}
}  // namespace

int main() {
  fortis::testing::UnitSuite suite;
  suite.Run("minimum suffices", MinimumThatSufficesStartsNoWorker);
  suite.Run("default maximum is a fixed pool", DefaultMaximumKeepsThePoolFixed);
  suite.Run("growth under backlog and the cap", BacklogGrowsThePoolUpToItsMaximum);
  suite.Run("retirement after idle and slot reuse", UnusedWorkersRetireAndTheirSlotsAreReused);
  suite.Run("stop with extra workers running", StopJoinsExtraWorkersAndClosesTheQueue);
  suite.Run("stop after retirement", StopJoinsWorkersThatHaveRetired);
  suite.Run("configuration bounds and queue capacity", ConfigurationBoundsAndQueueCapacity);
  return suite.Finish("http_worker_pool_test");
}
