#include "sandbox_app.h"
#include "file_descriptor.h"
#include <stdexcept>
#if defined(__linux__) && !defined(FORTIS_UNIKRAFT)
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fortis::operations::sandbox {
namespace {
void Require(bool condition) {
  if (!condition) throw std::runtime_error("sandbox application unavailable");
}
#if defined(__linux__) && !defined(FORTIS_UNIKRAFT)
bool JobName(std::string_view value) {
  return !value.empty() && value.size() <= 48 && value.front() >= 'a' && value.front() <= 'z' &&
         std::all_of(value.begin(), value.end(),
                     [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}
/// Wait until the descriptor is ready or the deadline passes; false on the deadline.
bool Ready(int fd, short events, Deadline deadline) {
  for (;;) {
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    if (remaining <= 0) return false;
    pollfd poller{fd, events, 0};
    const int result = poll(&poller, 1, static_cast<int>(std::min<long long>(remaining, 60000)));
    if (result < 0 && errno == EINTR) continue;
    Require(result >= 0 && !(poller.revents & POLLNVAL));
    if (result > 0) return true;
  }
}

base::FileDescriptor ConnectApp(std::string_view endpoints, std::string_view job, Deadline deadline) {
  Require(endpoints.size() > 1 && endpoints.size() < 512 && endpoints.front() == '/' &&
          endpoints.find('\0') == std::string_view::npos && JobName(job));
  const std::string directory_path = std::string(endpoints) + '/' + std::string(job);
  // The job's directory was made by the host's administrator; what is in it was not.
  const base::FileDescriptor directory(open(directory_path.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  struct stat owner {};
  Require(directory.get() >= 0 && fstat(directory.get(), &owner) == 0 && S_ISDIR(owner.st_mode) && owner.st_uid != 0 &&
          owner.st_uid != geteuid());
  const base::FileDescriptor object(
      openat(directory.get(), std::string(kEndpointSocket).c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
  struct stat info {};
  Require(object.get() >= 0 && fstat(object.get(), &info) == 0 && S_ISSOCK(info.st_mode) &&
          info.st_uid == owner.st_uid);
  // Connect to the object that was just checked. Its name could be made to
  // mean something else between the check and a connect by name.
  sockaddr_un address{};
  address.sun_family = AF_UNIX;
  const int written = snprintf(address.sun_path, sizeof(address.sun_path), "/proc/self/fd/%d", object.get());
  Require(written > 0 && static_cast<size_t>(written) < sizeof(address.sun_path));
  base::FileDescriptor channel(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
  Require(channel.get() >= 0);
  if (connect(channel.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
    Require(errno == EINPROGRESS);
    Require(Ready(channel.get(), POLLOUT, deadline));
    int error = 0;
    socklen_t length = sizeof(error);
    Require(getsockopt(channel.get(), SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error == 0);
  }
  return channel;
}
#endif
}  // namespace

bool AppListening(std::string_view endpoints, std::string_view job, Deadline deadline) {
#if defined(__linux__) && !defined(FORTIS_UNIKRAFT)
  try {
    const auto channel = ConnectApp(endpoints, job, deadline);
    return channel.get() >= 0;
  } catch (const std::runtime_error&) {
    return false;
  }
#else
  (void)endpoints;
  (void)job;
  (void)deadline;
  return false;
#endif
}

std::string AppExchange(std::string_view endpoints, std::string_view job, std::string_view request, size_t reply_limit,
                        Deadline deadline) {
#if defined(__linux__) && !defined(FORTIS_UNIKRAFT)
  Require(!request.empty() && reply_limit > 0);
  const auto channel = ConnectApp(endpoints, job, deadline);
  Transmit(channel.get(), request.data(), request.size(), deadline);
  std::string reply;
  std::array<char, 16384> buffer{};
  for (;;) {
    Require(Ready(channel.get(), POLLIN, deadline));
    const ssize_t count = recv(channel.get(), buffer.data(), buffer.size(), MSG_DONTWAIT);
    if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
    Require(count >= 0);
    if (count == 0) break;
    Require(static_cast<size_t>(count) <= reply_limit - reply.size());
    reply.append(buffer.data(), static_cast<size_t>(count));
  }
  return reply;
#else
  (void)endpoints;
  (void)job;
  (void)request;
  (void)reply_limit;
  (void)deadline;
  Require(false);
  return {};
#endif
}
}  // namespace fortis::operations::sandbox
