#pragma once
#include "threading.h"
#include <new>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>
#include <time.h>

namespace fortis::http {
/** Optional connection transport. The ingress owner registers before dispatch
 * and retains it (and the fd) until Finish is observed after the last writer.
 * Only the current request owner may read/write; Finish transfers ownership
 * back to ingress. Shutdown may interrupt the socket, never free this object.
 */
class HttpTransport {
 public:
  virtual ~HttpTransport() = default;
  virtual ssize_t Read(char* bytes, size_t length) = 0;
  virtual bool Write(const char* bytes, size_t length, const timespec& deadline) = 0;
  virtual bool KeepAlive() const = 0;
  virtual void Written(bool success) = 0;
  virtual void DisallowReuse() = 0;
  virtual void Finish() = 0;
};
namespace transport_detail {
struct Entry { int fd = -1; HttpTransport* transport = nullptr; };
// The table every process starts with. ReserveHttpTransports replaces it with
// a larger one for an ingress that allows more connections.
constexpr size_t kDefaultCapacity = 256;
inline Entry default_entries[kDefaultCapacity];
inline Entry* entries = default_entries;
inline size_t capacity = kDefaultCapacity;
inline base::Mutex mutex;
// A descriptor's entry is the first free slot at or after `fd % capacity`
// when it registers, so a lookup of a registered descriptor ends after a few
// steps instead of a scan of the whole table. A descriptor that is absent
// costs one pass over the table, as before.
inline Entry* Find(int fd) {
  size_t index = static_cast<size_t>(fd) % capacity;
  for (size_t step = 0; step < capacity; ++step) {
    if (entries[index].fd == fd) return &entries[index];
    if (++index == capacity) index = 0;
  }
  return nullptr;
}
}
/// Startup only: makes room for `count` registered transports. The table only
/// grows. False when a transport is registered, or the table cannot be allocated.
inline bool ReserveHttpTransports(size_t count) {
  base::LockGuard lock(transport_detail::mutex);
  if (count <= transport_detail::capacity) return true;
  for (size_t i = 0; i < transport_detail::capacity; ++i)
    if (transport_detail::entries[i].fd != -1) return false;
  auto* larger = new (std::nothrow) transport_detail::Entry[count];
  if (!larger) return false;
  if (transport_detail::entries != transport_detail::default_entries) delete[] transport_detail::entries;
  transport_detail::entries = larger;
  transport_detail::capacity = count;
  return true;
}
/// Borrow only while owning this connection. Registry removal requires Finish.
inline HttpTransport* FindHttpTransport(int fd) {
  if (fd < 0) return nullptr;
  base::LockGuard lock(transport_detail::mutex);
  const auto* entry = transport_detail::Find(fd);
  return entry ? entry->transport : nullptr;
}
/// Ingress-only registration/removal. Null removes; repeated registration of
/// the same owner is idempotent. False means invalid fd, occupied fd or full table.
inline bool RegisterHttpTransport(int fd, HttpTransport* transport) {
  if (fd < 0) return false;
  base::LockGuard lock(transport_detail::mutex);
  if (auto* entry = transport_detail::Find(fd)) {
    if (transport && entry->transport != transport) return false;
    entry->fd = transport ? fd : -1;
    entry->transport = transport;
    return true;
  }
  if (!transport) return false;
  size_t index = static_cast<size_t>(fd) % transport_detail::capacity;
  for (size_t step = 0; step < transport_detail::capacity; ++step) {
    auto& entry = transport_detail::entries[index];
    if (entry.fd == -1) {
      entry.fd = fd;
      entry.transport = transport;
      return true;
    }
    if (++index == transport_detail::capacity) index = 0;
  }
  return false;
}
/// Finish a dispatched request, or close an ordinary unregistered socket.
inline void CloseHttpConnection(int fd) {
  if (auto* transport = FindHttpTransport(fd)) transport->Finish();
  else close(fd);
}
}  // namespace fortis::http
