#pragma once

#include "file_descriptor.h"
#include "threading.h"

namespace fortis::storage {
class KvStore;
}

namespace fortis::app {
/** Serves one checkpoint at a time on a host-owned, private Unix listener.
 * Both stores are borrowed until Stop returns. There is no public route. */
class DataBackupServer {
 public:
  ~DataBackupServer();
  bool Start(const char* descriptor, storage::KvStore* primary, storage::KvStore* prices);
  void Stop();

 private:
  void Run();
  bool Serve(int client);
  bool Send(int client, const void* bytes, size_t size) const;

  base::FileDescriptor listener_;
  storage::KvStore* primary_ = nullptr;
  storage::KvStore* prices_ = nullptr;
  std::atomic<bool> stopping_{false};
  base::Thread worker_;
};
}  // namespace fortis::app
