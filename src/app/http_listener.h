#pragma once

// The public HTTP listener: the bounded accept queue and the worker pool
// that dispatch to the router, the accept loop, and the isolated /healthz
// listener (FORTIS_HEALTH_PORT).

#include "http_server.h"
#include "http_worker_scaling.h"
#include "file_descriptor.h"
#include "threading.h"

#include <arpa/inet.h>
#include <memory>
#include <pthread.h>
#include <stddef.h>
#include <time.h>

namespace fortis::operations { class ApiTelemetry; }

namespace fortis::app {

// The workers that always run. FORTIS_HTTP_MAX_WORKERS allows the pool to
// start more under load, up to kHttpWorkerHardMax (config/native_config.h
// validates the setting against the same numbers).
constexpr size_t kHttpWorkerCount = 4;
constexpr size_t kHttpWorkerHardMax = 32;
// A worker above the minimum retires after it was not needed for this long
// (http_worker_scaling.h states the exact rule).
constexpr uint64_t kHttpWorkerIdleRetireMs = 30000;
constexpr unsigned kHttpDrainMs = 1000;

// On a gated launch the public listener stays with the keeper while this
// process serves the private probe listener. EOF without activation is fatal.
class AdmissionGate {
 public:
  bool Open();
  bool Refresh();
  int ControlFd() const { return control_.get(); }
  int Listener(int public_listener) const { return probe_.get() >= 0 ? probe_.get() : public_listener; }

 private:
  base::FileDescriptor control_, probe_;
};
// A 100-device mixed Portfolio burst can open 200 connections. The bounded
// queue has headroom for this burst and uses an explicit overload response.
// This is the default capacity; ConfigureHttpWorkers can raise it, up to
// kPendingConnectionHardMax, for a host that allows more connections.
constexpr size_t kPendingConnectionCapacity = 256;
constexpr size_t kPendingConnectionHardMax = 4096;

struct PendingConnection {
  int client = -1;
  char remote_ip[INET_ADDRSTRLEN]{};
  timespec accepted{};
};

struct HttpWorkerPool;
struct HttpWorkerContext {
  HttpWorkerPool* pool = nullptr;
  size_t index = 0;
};
// Empty: no thread. Running: a thread serves requests. Exited: the thread
// retired and returned; its handle is joined before the slot is used again.
enum class HttpWorkerSlot : unsigned char { Empty, Running, Exited };

// All fields are guarded by `mutex` once the workers have started. The ring
// lives in `default_pending` unless a larger capacity was configured, so the
// default configuration allocates nothing.
struct HttpWorkerPool {
  http::HttpRouter* router = nullptr;
  PendingConnection default_pending[kPendingConnectionCapacity]{};
  std::unique_ptr<PendingConnection[]> extended_pending;
  PendingConnection* pending = default_pending;
  size_t pending_capacity = kPendingConnectionCapacity;
  fortis::base::ThreadHandle workers[kHttpWorkerHardMax];
  HttpWorkerContext contexts[kHttpWorkerHardMax]{};
  HttpWorkerSlot slots[kHttpWorkerHardMax]{};
  size_t head = 0;
  size_t count = 0;
  // Worker threads that serve requests, and those that hold one right now.
  size_t running = 0;
  size_t busy = 0;
  // Idle workers that the scaler has told to retire and that have not yet.
  size_t retiring = 0;
  size_t max_workers = kHttpWorkerCount;
  uint64_t idle_retire_ms = kHttpWorkerIdleRetireMs;
  HttpWorkerScaler scaler;
  int active_clients[kHttpWorkerHardMax]{};
  bool stopping = false;
  fortis::base::Mutex mutex;
  fortis::base::ConditionVariable available;
};

// Sets the queue capacity and the largest number of workers. Call before
// StartHttpWorkers. False, with nothing changed, when a value is outside
// [kPendingConnectionCapacity, kPendingConnectionHardMax] or
// [kHttpWorkerCount, kHttpWorkerHardMax], or the larger ring cannot be
// allocated.
bool ConfigureHttpWorkers(HttpWorkerPool* pool, size_t pending_capacity, size_t max_workers);
// Starts the kHttpWorkerCount permanent workers (256 KiB stacks); returns how
// many started, 0 after joining the partial set when one fails.
size_t StartHttpWorkers(HttpWorkerPool* pool);
// Queues one accepted connection or admitted request for the workers. The
// caller holds pool->mutex. Starts one more worker when no idle worker is
// left and the pool may grow; a worker that cannot be started is not an
// error, because the running workers still serve the queue. False, with
// nothing queued, when the queue is full or the pool is stopping.
bool QueueHttpConnection(HttpWorkerPool* pool, int client, const char* remote_ip);
// Closes queued connections, shuts down active ones and joins every worker,
// including those started under load and those that have retired.
void StopHttpWorkers(HttpWorkerPool* pool);

// A listening IPv4 socket on INADDR_ANY:`port` (SO_REUSEADDR), or -1 with
// errno from bind/listen. When FORTIS_LISTEN_FDS ("PORT=FD,...") is set, the
// orchestrator owns every listener: the listed descriptor is adopted with
// this backlog and nothing is bound; an unlisted port fails (EADDRNOTAVAIL).
int ListenOnPort(unsigned port, int backlog);

// Accepts until a shutdown signal, queueing each connection for the workers
// (a full queue answers the admission overload). Resource exhaustion backs
// off and keeps serving. Returns false when accept failed fatally.
bool RunAcceptLoop(int server, HttpWorkerPool* pool, operations::ApiTelemetry* telemetry, AdmissionGate& gate,
                   http::ResponseHandoff& responses);

// The isolated health listener: its own router (GET /healthz only), one
// thread, one connection at a time, until shutdown.
struct HealthListener {
  http::HttpRouter router;
  int server = -1;
  fortis::base::ThreadHandle thread;
  static void* Run(void* context);
  bool Start(unsigned port);
  void Stop();
};

}  // namespace fortis::app
