#pragma once
#include "sandbox_socket.h"
#include <cstddef>
#include <string>
#include <string_view>

namespace fortis::operations::sandbox {
/// The directory beside the broker's socket in which each job with an HTTP endpoint has its own.
inline constexpr std::string_view kEndpointDirectory = "apps";
/// The socket a job listens on, inside its directory.
inline constexpr std::string_view kEndpointSocket = "http.sock";

/// Probe the checked application socket with a connection that sends no data.
bool AppListening(std::string_view endpoints, std::string_view job, Deadline deadline);

/** Send `request` to a job's application over its Unix socket and return
 * everything it answers until it closes, at most `reply_limit` bytes.
 *
 * `endpoints` is the absolute directory that holds one directory per job
 * (`/run/fortis-sandbox/apps`); `job` is the job's ID. The application is not
 * trusted, and it owns its directory, so it can put anything where its socket
 * should be. The object there is opened without following a link and must be
 * a socket owned by the same user as the directory, which is neither root nor
 * this process's user; the connection is made to that opened object, not to
 * its name. A link to another job's socket or to the broker is refused.
 *
 * The bytes returned are whatever the application wrote: the caller parses
 * them as untrusted input. One absolute deadline covers connecting, sending
 * and receiving. Throws runtime_error with a fixed message on every failure,
 * including a reply over the limit. Synchronous; safe from several threads,
 * each call uses its own connection. Linux native only.
 */
std::string AppExchange(std::string_view endpoints, std::string_view job, std::string_view request, size_t reply_limit,
                        Deadline deadline);
}  // namespace fortis::operations::sandbox
