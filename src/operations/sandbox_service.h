#pragma once

#include "clock.h"
#include "http_server.h"
#include "kv_store.h"
#include "status.h"

#include <chrono>
#include <memory>
#include <string>
#include <string_view>

namespace fortis::operations {

namespace sandbox { class JobBroker; }

/** Settings of the sandbox service. Fixed-size, copied at start.
 * `grant_token` is what stands in for a payment until payments exist: a
 * request that presents it may create a sandbox. Empty: nobody can.
 */
struct SandboxServiceConfig {
  char socket[256]{};  ///< The broker's Unix socket; applications' sockets are in `apps/` beside it.
  char spool[256]{};   ///< Where a program file is left for the broker, named after its job.
  char grant_token[129]{};
};

struct SandboxServiceDeps {
  storage::KvStore& kv;
  // Borrowed for the lifetime of the worker pool. Defaults use the host socket
  // and system clock.
  sandbox::JobBroker* broker = nullptr;
  base::Clock& clock = base::SystemClock();
  // Defaults to a bounded connection to the checked job socket.
  bool (*app_listening)(std::string_view endpoints, std::string_view job,
                        std::chrono::steady_clock::time_point deadline) = nullptr;
};

/** Sandboxes that agents rent, and their applications, behind
 * FORTIS_NATIVE_SANDBOX_CANARY. A sandbox has an owner and a paid-until
 * time; an application is one program in it, which runs as a job on the
 * host and answers HTTP on a Unix socket. This service decides who may do
 * what; the host only isolates.
 *
 *   POST   /api/v1/sandbox/sandboxes                              create a sandbox (grant token)
 *   GET    /api/v1/sandbox/sandboxes/:sandbox, /sandbox/:sandbox  the sandbox page: its applications
 *   PUT    /api/v1/sandbox/sandboxes/:sandbox/applications/:app   upload and start an application (owner)
 *   DELETE /api/v1/sandbox/sandboxes/:sandbox/applications/:app   stop and remove it (owner)
 *   ANY    /sandbox/:sandbox/:app[/...]                           the application itself
 *
 * Every request is answered by one of a few worker threads, never on the
 * router's thread: talking to the broker or to an application can take
 * seconds, and an application is not trusted to answer at all. When all
 * workers are busy the answer is 503.
 */
class SandboxService {
 public:
  static base::Result<SandboxService> Create(const SandboxServiceConfig& config, SandboxServiceDeps deps);
  SandboxService(SandboxService&&) noexcept;
  SandboxService(const SandboxService&) = delete;
  SandboxService& operator=(const SandboxService&) = delete;
  ~SandboxService();
  /// Startup only. The handoff is borrowed until Stop.
  bool Register(http::HttpRouter& router, http::HttpResponseHandoff& handoff);
  /// Answers what is queued with 503 and joins the workers. Idempotent.
  void Stop();

 private:
  struct Impl;
  struct ImplDeleter {
    void operator()(Impl* impl) const;
  };
  explicit SandboxService(Impl* impl);
  std::unique_ptr<Impl, ImplDeleter> impl_;
};

namespace sandbox {
/// What an application answered, reduced to what the node passes on.
struct AppAnswer {
  int status = 0;
  const char* content_type =
      "application/octet-stream";  ///< One of a fixed set of types, never the application's own text.
  std::string location;            ///< The Location header, when it is a path or relative; empty otherwise.
  std::string body;
};
/** Parse an application's HTTP/1.x answer strictly: a status from 200 to
 * 599, headers, and a body that is everything after them (the application
 * closes the connection) and agrees with Content-Length when there is one.
 * A chunked answer is refused. `raw` is untrusted. False: not an answer to
 * pass on.
 */
bool ParseAppAnswer(std::string_view raw, AppAnswer* out);
/// A fixed-length host job name derived from the sandbox, application and start identifier.
std::string JobId(std::string_view sandbox, std::string_view app, uint64_t attempt_id);
/// `[a-z][a-z0-9-]*`, at most `limit` characters: a sandbox or application ID.
bool Name(std::string_view value, size_t limit);
}  // namespace sandbox

}  // namespace fortis::operations
