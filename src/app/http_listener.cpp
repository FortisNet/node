#include "exception_boundary.h"
#include "http_listener.h"
#include "http_transport.h"
#include "log.h"

#include "api_telemetry.h"
#include "clock.h"
#include "play_integrity_enrollment.h"
#include "shutdown_signal.h"
#include "threading.h"

#include <charconv>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <new>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef __APPLE__
#include <libproc.h>
#endif

#ifdef FORTIS_UNIKRAFT
#include <uk/config.h>
#endif

namespace fortis::app {

// A Play Integrity enrollment holds its worker while Google answers (up to
// 25 s). POST /v1/devices admits fewer of them than there are workers, so a
// Google stall alone can never take every worker (play_integrity_enrollment.h,
// "Route admission"). Keep this true if either number changes.
static_assert(fortis::auth::kPlayEnrollRouteMaxConcurrent < kHttpWorkerCount,
              "Play enrollments must leave at least one HTTP worker free");
#ifdef FORTIS_UNIKRAFT
static_assert(CONFIG_LWIP_NUM_TCPCON >=
                  kPendingConnectionCapacity + kHttpWorkerCount +
                      http::HttpResponseHandoff::kCapacity + 64,
              "Reserve guest sockets beyond the bounded HTTP pipeline");
static_assert(CONFIG_LIBPOSIX_FDTAB_MAXFDS > CONFIG_LWIP_NUM_TCPCON,
              "Reserve guest descriptors for non-socket resources");
#endif

namespace {

constexpr size_t kHttpWorkerStackBytes = 256 * 1024;

uint64_t MonotonicMs(const timespec& time) {
  return static_cast<uint64_t>(time.tv_sec) * 1000 + static_cast<uint64_t>(time.tv_nsec) / 1000000;
}

uint64_t MonotonicNowMs() {
  timespec now{};
  clock_gettime(CLOCK_MONOTONIC, &now);
  return MonotonicMs(now);
}

// Joins the workers that have retired. The caller holds pool->mutex. A
// retired worker marked its slot under this mutex as its last locked step,
// so it no longer needs the mutex and the join only waits for its return.
void ReapRetiredHttpWorkers(HttpWorkerPool* pool, size_t except) {
  for (size_t i = 0; i < kHttpWorkerHardMax; ++i)
    if (i != except && pool->slots[i] == HttpWorkerSlot::Exited && pool->workers[i].Join())
      pool->slots[i] = HttpWorkerSlot::Empty;
}

// Waits for work, for shutdown or, while the pool is above its minimum, for
// the end of the scaler's window. Returns false when this worker must leave:
// the pool is stopping, or the scaler retired it (its slot is then Exited).
bool AwaitHttpWork(HttpWorkerPool* pool, size_t index, fortis::base::UniqueLock& lock) {
  for (;;) {
    if (pool->stopping) return false;
    if (pool->count != 0) return true;
    if (pool->running <= kHttpWorkerCount) {
      pool->available.Wait(lock);
      continue;
    }
    const uint64_t now = MonotonicNowMs();
    const size_t retired = pool->scaler.TakeRetirements(pool->running - pool->retiring, pool->busy, 0, now);
    pool->retiring += retired;
    if (pool->retiring > 0) {
      --pool->retiring;
      --pool->running;
      // At most one retired thread stays unjoined: each one that leaves joins
      // those that left before it. Growth and StopHttpWorkers join the last.
      ReapRetiredHttpWorkers(pool, index);
      pool->slots[index] = HttpWorkerSlot::Exited;
      if (retired > 1) pool->available.Broadcast();
      return false;
    }
    const uint64_t review = pool->scaler.NextReviewMs();
    const uint64_t wait_ms = review > now ? review - now : 1;
    timespec deadline{};
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += static_cast<time_t>(wait_ms / 1000);
    deadline.tv_nsec += static_cast<long>(wait_ms % 1000) * 1000000;
    if (deadline.tv_nsec >= 1000000000) {
      ++deadline.tv_sec;
      deadline.tv_nsec -= 1000000000;
    }
    (void)pool->available.WaitUntil(lock, deadline);
  }
}

void http_worker(HttpWorkerContext* context) {
  HttpWorkerPool* pool = context->pool;
  for (;;) {
    fortis::base::UniqueLock lock(pool->mutex);
    if (!AwaitHttpWork(pool, context->index, lock)) return;
    PendingConnection connection = pool->pending[pool->head];
    pool->pending[pool->head] = PendingConnection{};
    pool->head = (pool->head + 1) % pool->pending_capacity;
    --pool->count;
    ++pool->busy;
    pool->active_clients[context->index] = connection.client;
    lock.Unlock();

    http::HttpRouter* router = pool->router;
    const bool transferred = router->Dispatch(connection.client, connection.remote_ip, &connection.accepted);
    lock.Lock();
    pool->active_clients[context->index] = -1;
    --pool->busy;
    const bool stopping = pool->stopping;
    lock.Unlock();
    if (!transferred)
      http::CloseHttpConnection(connection.client);
    if (stopping) return;
  }
}

// Starts one worker in a free slot. The caller holds pool->mutex.
bool StartHttpWorker(HttpWorkerPool* pool) {
  ReapRetiredHttpWorkers(pool, kHttpWorkerHardMax);
  size_t slot = 0;
  while (slot < kHttpWorkerHardMax && pool->slots[slot] != HttpWorkerSlot::Empty) ++slot;
  if (slot == kHttpWorkerHardMax) return false;
  pool->contexts[slot] = {pool, slot};
  pool->active_clients[slot] = -1;
  if (!pool->workers[slot].Start(http_worker, &pool->contexts[slot], kHttpWorkerStackBytes)) return false;
  pool->slots[slot] = HttpWorkerSlot::Running;
  ++pool->running;
  return true;
}

}  // namespace

bool ConfigureHttpWorkers(HttpWorkerPool* pool, size_t pending_capacity, size_t max_workers) {
  if (pending_capacity < kPendingConnectionCapacity || pending_capacity > kPendingConnectionHardMax ||
      max_workers < kHttpWorkerCount || max_workers > kHttpWorkerHardMax)
    return false;
#ifdef FORTIS_UNIKRAFT
  // The guest's socket table is sized at build time for the default pipeline
  // (the static assertion above); a larger one has no sockets to use.
  if (pending_capacity != kPendingConnectionCapacity || max_workers != kHttpWorkerCount) return false;
#endif
  fortis::base::LockGuard lock(pool->mutex);
  if (pool->running != 0 || pool->count != 0) return false;
  if (pending_capacity != pool->pending_capacity) {
    std::unique_ptr<PendingConnection[]> ring;
    if (pending_capacity > kPendingConnectionCapacity) {
      ring.reset(new (std::nothrow) PendingConnection[pending_capacity]);
      if (!ring) return false;
    }
    pool->extended_pending = std::move(ring);
    pool->pending = pool->extended_pending ? pool->extended_pending.get() : pool->default_pending;
    pool->pending_capacity = pending_capacity;
    pool->head = 0;
  }
  pool->max_workers = max_workers;
  return true;
}

size_t StartHttpWorkers(HttpWorkerPool* pool) {
  fortis::base::UniqueLock lock(pool->mutex);
  pool->scaler.Configure({kHttpWorkerCount, pool->max_workers, pool->idle_retire_ms}, MonotonicNowMs());
  for (size_t i = 0; i < kHttpWorkerHardMax; ++i) {
    pool->active_clients[i] = -1;
    pool->slots[i] = HttpWorkerSlot::Empty;
  }
  pool->running = pool->busy = pool->retiring = 0;
  // The workers wait for this mutex until every permanent worker has started.
  while (pool->running < kHttpWorkerCount) {
    if (StartHttpWorker(pool)) continue;
    pool->stopping = true;
    pool->available.Broadcast();
    lock.Unlock();
    for (auto& worker : pool->workers) worker.Join();
    lock.Lock();
    for (auto& slot : pool->slots) slot = HttpWorkerSlot::Empty;
    pool->running = 0;
    return 0;
  }
  return pool->running;
}

bool QueueHttpConnection(HttpWorkerPool* pool, int client, const char* remote_ip) {
  if (pool->stopping || pool->count == pool->pending_capacity) return false;
  PendingConnection& pending = pool->pending[(pool->head + pool->count) % pool->pending_capacity];
  pending.client = client;
  clock_gettime(CLOCK_MONOTONIC, &pending.accepted);
  snprintf(pending.remote_ip, sizeof(pending.remote_ip), "%s", remote_ip ? remote_ip : "");
  ++pool->count;
  // With the default maximum the pool never grows and nothing below starts
  // or keeps a thread; the scaler only records what it saw.
  const size_t staying = pool->running - pool->retiring;
  pool->scaler.Observe(staying, pool->busy, pool->count);
  if (pool->scaler.ShouldGrow(staying, pool->busy, pool->count)) {
    // Keep a worker that was about to retire before starting another thread.
    if (pool->retiring > 0) --pool->retiring;
    else (void)StartHttpWorker(pool);
  }
  pool->available.Signal();
  return true;
}

void StopHttpWorkers(HttpWorkerPool* pool) {
  // Queued connections are closed outside the mutex, a bounded batch at a
  // time, whatever capacity was configured. No worker takes one meanwhile:
  // a worker that sees `stopping` leaves without reading the queue.
  constexpr size_t kBatch = 64;
  bool joinable[kHttpWorkerHardMax]{};
  for (bool first = true;; first = false) {
    int queued_clients[kBatch];
    size_t queued_count = 0;
    fortis::base::UniqueLock lock(pool->mutex);
    pool->stopping = true;
    while (pool->count && queued_count < kBatch) {
      PendingConnection& connection = pool->pending[pool->head];
      queued_clients[queued_count++] = connection.client;
      connection = PendingConnection{};
      pool->head = (pool->head + 1) % pool->pending_capacity;
      --pool->count;
    }
    if (first) {
      for (size_t i = 0; i < kHttpWorkerHardMax; ++i) {
        if (pool->active_clients[i] >= 0 && pool->slots[i] == HttpWorkerSlot::Running)
          shutdown(pool->active_clients[i], SHUT_RDWR);
        joinable[i] = pool->slots[i] != HttpWorkerSlot::Empty;
      }
      pool->available.Broadcast();
    }
    lock.Unlock();
    for (size_t i = 0; i < queued_count; ++i) http::CloseHttpConnection(queued_clients[i]);
    if (queued_count < kBatch) break;
  }
  // `stopping` is set: no worker starts or retires any more, so the set of
  // threads to join is final.
  for (size_t i = 0; i < kHttpWorkerHardMax; ++i)
    if (joinable[i]) pool->workers[i].Join();
  fortis::base::LockGuard lock(pool->mutex);
  for (auto& slot : pool->slots) slot = HttpWorkerSlot::Empty;
  pool->running = pool->busy = pool->retiring = 0;
}

namespace {

// FORTIS_LISTEN_FDS is "PORT=FD[,PORT=FD...]". Returns the descriptor for
// `port`, -1 when the port is not listed, or -2 when the text is malformed.
int InheritedDescriptor(const char* text, unsigned port) {
  int found = -1;
  while (*text) {
    unsigned long values[2] = {0, 0};
    for (int field = 0; field < 2; ++field) {
      size_t digits = 0;
      for (; *text >= '0' && *text <= '9'; ++text, ++digits) {
        values[field] = values[field] * 10 + static_cast<unsigned long>(*text - '0');
        if (values[field] > 65535) return -2;
      }
      if (!digits || *text != (field == 0 ? '=' : (*text ? ',' : '\0'))) return -2;
      if (*text) ++text;
    }
    if (values[0] == port) found = static_cast<int>(values[1]);
  }
  return found;
}

bool IsListening(int descriptor) {
#ifdef __APPLE__
  // Darwin exposes the accept flag through socket descriptor information.
  socket_fdinfo info{};
  return proc_pidfdinfo(getpid(), descriptor, PROC_PIDFDSOCKETINFO, &info, sizeof(info)) == sizeof(info) &&
         (info.psi.soi_options & SO_ACCEPTCONN) != 0;
#else
  int accepting = 0;
  socklen_t size = sizeof(accepting);
  return getsockopt(descriptor, SOL_SOCKET, SO_ACCEPTCONN, &accepting, &size) == 0 && accepting != 0;
#endif
}

// A descriptor handed over by the orchestrator must already be a listening
// IPv4 stream socket. Re-listening only applies this caller's backlog.
int AdoptListener(int descriptor, int backlog) {
  int type = 0;
  socklen_t size = sizeof(type);
  sockaddr_in address{};
  socklen_t address_size = sizeof(address);
  if (descriptor < 3 || getsockopt(descriptor, SOL_SOCKET, SO_TYPE, &type, &size) != 0 || type != SOCK_STREAM ||
      !IsListening(descriptor) || getsockname(descriptor, reinterpret_cast<sockaddr*>(&address), &address_size) != 0 ||
      address.sin_family != AF_INET || fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0 ||
      listen(descriptor, backlog) != 0) {
    errno = EADDRNOTAVAIL;
    return -1;
  }
  return descriptor;
}

}  // namespace

int ListenOnPort(unsigned port, int backlog) {
  // Under the orchestrator this process binds nothing: every listener is
  // inherited, so an unlisted port is refused instead of opened.
  const char* inherited = getenv("FORTIS_LISTEN_FDS");
  if (inherited && *inherited) {
    const int descriptor = InheritedDescriptor(inherited, port);
    if (descriptor >= 0) return AdoptListener(descriptor, backlog);
    errno = descriptor == -2 ? EINVAL : EADDRNOTAVAIL;
    return -1;
  }
  const int server = socket(AF_INET, SOCK_STREAM, 0);
  if (server < 0) return -1;
  const int reuse = 1;
  setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = htons(static_cast<unsigned short>(port));
  if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
      listen(server, backlog) == 0) return server;
  const int error = errno;
  close(server);
  errno = error;
  return -1;
}

bool AdmissionGate::Open() {
  const char* value = getenv("FORTIS_ACTIVATION_FD");
  if (!value) return true;
  if (!getenv("FORTIS_LISTEN_FDS")) return false;
  const char* end = value + std::strlen(value);
  int descriptor = -1;
  const auto parsed = std::from_chars(value, end, descriptor);
  sockaddr_storage peer{};
  socklen_t length = sizeof(peer);
  int type = 0;
  socklen_t type_size = sizeof(type);
  if (parsed.ec != std::errc{} || parsed.ptr != end || descriptor < 3 ||
      getsockopt(descriptor, SOL_SOCKET, SO_TYPE, &type, &type_size) != 0 || type != SOCK_STREAM ||
      getpeername(descriptor, reinterpret_cast<sockaddr*>(&peer), &length) != 0 || peer.ss_family != AF_UNIX ||
      fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0) return false;
  control_.reset(descriptor);
  probe_.reset(ListenOnPort(8083, 16));
  if (probe_.get() < 0) return false;
  const int flags = fcntl(probe_.get(), F_GETFL);
  sockaddr_in loopback{};
  length = sizeof(loopback);
  return flags >= 0 && fcntl(probe_.get(), F_SETFL, flags | O_NONBLOCK) == 0 &&
         getsockname(probe_.get(), reinterpret_cast<sockaddr*>(&loopback), &length) == 0 &&
         loopback.sin_addr.s_addr == htonl(INADDR_LOOPBACK);
}

bool AdmissionGate::Refresh() {
  if (control_.get() < 0) return true;
  char value = 0;
  const auto received = recv(control_.get(), &value, 1, MSG_DONTWAIT);
  if (received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return true;
  if (received != 1 || value != '1') return false;
  probe_.reset();
  control_.reset();
  return true;
}

bool RunAcceptLoop(int server, HttpWorkerPool* pool, operations::ApiTelemetry* telemetry, AdmissionGate& gate,
                   http::ResponseHandoff& responses) {
  HttpWorkerPool& worker_pool = *pool;
  operations::ApiTelemetry& api_telemetry = *telemetry;
  unsigned accept_exhaustions = 0;
  while (!ShutdownRequested()) {
    if (!gate.Refresh()) return false;
    pollfd listener{gate.Listener(server), POLLIN, 0};
    const int ready = poll(&listener, 1, 50);
    if (ready < 0 && errno != EINTR) return false;
    if (listener.revents & (POLLERR | POLLNVAL)) return false;
    if (!(listener.revents & POLLIN) || ShutdownRequested()) continue;
    sockaddr_in peer{};
    socklen_t peer_length = sizeof(peer);
    const int client = accept(listener.fd, reinterpret_cast<sockaddr*>(&peer), &peer_length);
    if (client < 0) {
      const int error = errno;
      if (error == EINTR || error == ECONNABORTED || error == EAGAIN || error == EWOULDBLOCK) continue;
      if (error == ENFILE || error == EMFILE || error == ENOBUFS || error == ENOMEM) {
        // Leave the listener and workers running so completed requests can
        // release sockets. Back off instead of spinning on a full table.
        api_telemetry.NoteAdmission(http::HttpAdmission::AcceptResourceExhaustion);
        if (accept_exhaustions++ % 50 == 0)
          fortis::base::LogWarn("app", "HTTP accept resource exhaustion: errno=%d consecutive=%u",
                  error, accept_exhaustions);
        const timespec pause{0, 20 * 1000 * 1000};
        nanosleep(&pause, nullptr);
        continue;
      }
      fortis::base::LogErrno(fortis::base::LogLevel::kError, "app", "accept", errno);
      return false;
    }
    if (ShutdownRequested()) {
      close(client);
      break;
    }
    accept_exhaustions = 0;
    char remote_ip[INET_ADDRSTRLEN]{};
    if (!inet_ntop(AF_INET, &peer.sin_addr, remote_ip, sizeof(remote_ip)))
      remote_ip[0] = '\0';
    fortis::base::UniqueLock lock(worker_pool.mutex);
    if (!QueueHttpConnection(&worker_pool, client, remote_ip)) {
      lock.Unlock();
      api_telemetry.NoteAdmission(http::HttpAdmission::ConnectionQueue);
      worker_pool.router->NoteEarlyRequestRefusal(503);
      http::WriteHttpAdmissionOverload(client);
      close(client);
      continue;
    }
  }
  auto& clock = fortis::base::SystemClock();
  const auto deadline = clock.MonotonicMs() + kHttpDrainMs;
  while (clock.MonotonicMs() < deadline) {
    fortis::base::UniqueLock lock(pool->mutex);
    const bool idle = pool->count == 0 && pool->busy == 0;
    lock.Unlock();
    if (idle && !responses.HasPending()) break;
    (void)poll(nullptr, 0, 10);
  }
  return true;
}

void* HealthListener::Run(void* context) {
  auto& listener = *static_cast<HealthListener*>(context);
  while (!ShutdownRequested()) {
    pollfd socket{listener.server, POLLIN, 0};
    if (poll(&socket, 1, 100) <= 0 || !(socket.revents & POLLIN)) continue;
    const int client = accept(listener.server, nullptr, nullptr);
    if (client < 0) continue;
    listener.router.Dispatch(client);
    close(client);
  }
  return nullptr;
}

bool HealthListener::Start(unsigned port) {
  server = ListenOnPort(port, 16);
  if (server < 0) return false;
  pthread_attr_t attributes;
  if (pthread_attr_init(&attributes) == 0) {
    const bool started = pthread_attr_setstacksize(&attributes, 256 * 1024) == 0 &&
        (thread.StartEntry<Run>(this, &attributes) ? 0 : -1) == 0;
    pthread_attr_destroy(&attributes);
    if (started) return true;
  }
  close(server);
  server = -1;
  return false;
}

void HealthListener::Stop() {
  if (server < 0) return;
  thread.Join();
  close(server);
  server = -1;
}

}  // namespace fortis::app
