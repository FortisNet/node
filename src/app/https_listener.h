#pragma once
#include "http_listener.h"
#include <memory>

namespace fortis::app {
namespace https_detail {
struct Ingress;
}
/** Connection ceilings of the built-in HTTPS listener. The defaults are the
 * values every host had before they became settings. FORTIS_HTTPS_MAX_CONNECTIONS
 * and FORTIS_HTTPS_MAX_CONNECTIONS_PER_ADDRESS (config/native_config.h) change
 * them. One connection slot costs memory only while a client uses it; see
 * docs/native-https.md, "Memory".
 */
struct HttpsLimits {
  static constexpr size_t kMinConnections = 64;
  static constexpr size_t kMaxConnections = 4096;
  // Both listeners together: TLS connections and plain redirect connections.
  size_t max_connections = 256;
  // At most max_connections. Connections from one client address.
  size_t max_connections_per_address = 224;
};
/** Direct public ingress. One bounded nonblocking reactor owns handshakes and
 * uploads; complete requests borrow the existing pool/router. No route worker
 * waits for a client upload or an idle keep-alive connection. Completion writers
 * wake ingress through a bounded nonblocking self-pipe; its descriptors outlive
 * every transport user, including a Finish call publishing its final state.
 * Construct after crypto initialization; destroy only after workers and response
 * handoff stop. Run interrupts sockets on exit but retains all transports.
 */
class HttpsListener {
 public:
  HttpsListener();
  ~HttpsListener();
  HttpsListener(const HttpsListener&) = delete;
  HttpsListener& operator=(const HttpsListener&) = delete;
  /// True when FORTIS_HTTPS_CERT_DIR is set. Invalid configuration fails Start.
  static bool Enabled();
  /// Borrows listener/pool/health until destruction. Binds redirect port itself.
  /// Start is single-use, including failure; destroy a refused candidate.
  /// False when a limit is outside its range (HttpsLimits) as well.
  bool Start(int listener, HttpWorkerPool& pool, http::HttpRouter& health, const HttpsLimits& limits = {});
  /// Serve until shutdown; false before successful Start or on fatal error.
  bool Run(AdmissionGate* gate = nullptr);

 private:
  std::unique_ptr<https_detail::Ingress> impl_;
};
}  // namespace fortis::app
