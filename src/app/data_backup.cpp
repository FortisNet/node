#include "data_backup.h"

#include "kv_store.h"

#include <algorithm>
#include <charconv>
#include <string.h>
#include <stdio.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/socket.h>

namespace fortis::app {

DataBackupServer::~DataBackupServer() { Stop(); }

bool DataBackupServer::Start(const char* descriptor, storage::KvStore* primary, storage::KvStore* prices) {
  if (!descriptor) return true;
#ifdef __Unikraft__
  (void)primary;
  (void)prices;
  return false;
#else
  int fd = -1;
  const char* end = descriptor + strlen(descriptor);
  const auto parsed = std::from_chars(descriptor, end, fd);
  if (!primary || parsed.ec != std::errc{} || parsed.ptr != end || fd < 3) return false;
  int type = 0;
  socklen_t type_length = sizeof(type);
  sockaddr_storage address{};
  socklen_t address_length = sizeof(address);
#ifdef __linux__
  int accepting = 0;
  socklen_t length = sizeof(accepting);
  if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &accepting, &length) != 0 || !accepting) return false;
#endif
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_length) != 0 || type != SOCK_STREAM ||
      getsockname(fd, reinterpret_cast<sockaddr*>(&address), &address_length) != 0 || address.ss_family != AF_UNIX ||
      fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0)
    return false;
  listener_.reset(fd);
  primary_ = primary;
  prices_ = prices;
  if (worker_.Start([this] { Run(); }, 512 * 1024)) return true;
  listener_.reset();
  return false;
#endif
}

void DataBackupServer::Stop() {
  stopping_.store(true, std::memory_order_relaxed);
  (void)worker_.Join();
  listener_.reset();
}

void DataBackupServer::Run() {
  while (!stopping_.load(std::memory_order_relaxed)) {
    pollfd wait{listener_.get(), POLLIN, 0};
    if (poll(&wait, 1, 200) <= 0 || !(wait.revents & POLLIN)) continue;
    const base::FileDescriptor client(accept(listener_.get(), nullptr, nullptr));
    if (client.get() >= 0 && fcntl(client.get(), F_SETFD, FD_CLOEXEC) == 0) (void)Serve(client.get());
  }
}

bool DataBackupServer::Send(int client, const void* bytes, size_t size) const {
  const auto* cursor = static_cast<const char*>(bytes);
  while (size && !stopping_.load(std::memory_order_relaxed)) {
    const auto sent = send(client, cursor, size, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (sent < 0 && errno == EINTR) continue;
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      pollfd wait{client, POLLOUT, 0};
      if (poll(&wait, 1, 200) < 0 && errno != EINTR) return false;
      continue;
    }
    if (sent <= 0) return false;
    const auto count = static_cast<size_t>(sent);
    cursor += count;
    size -= count;
  }
  return size == 0;
}

bool DataBackupServer::Serve(int client) {
  storage::KvCheckpoint primary, prices;
  if (!primary_->CaptureCheckpoint(prices_, primary, prices)) {
    constexpr char error[] = "FORTIS-DATA/1 busy\n";
    return Send(client, error, sizeof(error) - 1);
  }
  char header[96];
  const auto primary_size = static_cast<unsigned long long>(primary.Size());
  const int length = prices_ ? snprintf(header, sizeof(header), "FORTIS-DATA/1 %llu %llu\n", primary_size,
                                        static_cast<unsigned long long>(prices.Size()))
                             : snprintf(header, sizeof(header), "FORTIS-DATA/1 %llu -\n", primary_size);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(header) ||
      !Send(client, header, static_cast<size_t>(length)))
    return false;
  std::array<char, 64 * 1024> buffer;
  for (const auto* checkpoint : {&primary, &prices}) {
    for (uint64_t offset = 0; offset < checkpoint->Size();) {
      const auto count = static_cast<size_t>(std::min<uint64_t>(buffer.size(), checkpoint->Size() - offset));
      if (!checkpoint->Read(offset, buffer.data(), count) || !Send(client, buffer.data(), count)) return false;
      offset += count;
    }
  }
  constexpr char complete[] = "OK\n";
  return Send(client, complete, sizeof(complete) - 1);
}
}  // namespace fortis::app
