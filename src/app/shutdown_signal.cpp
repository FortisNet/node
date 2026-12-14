#include "shutdown_signal.h"

#include "file_descriptor.h"
#include <fcntl.h>
#include <signal.h>
#include <atomic>

namespace fortis::app {
namespace {

std::atomic<bool> shutdown_requested{false};
std::atomic<bool> certificate_reload{false};
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<int> signal_writer{-1};
static_assert(std::atomic<int>::is_always_lock_free);

// Signals can run on any worker. Publish the flag first, then wake poll.
// A full pipe already has a wake pending. Only async-signal-safe operations.
void wake_ingress() noexcept {
  const int fd = signal_writer.load(std::memory_order_relaxed);
  if (fd < 0) return;
  const int saved = errno;
  const unsigned char byte = 1;
  while (write(fd, &byte, 1) < 0 && errno == EINTR) {}
  errno = saved;
}

void request_reload(int) noexcept {
  certificate_reload.store(true, std::memory_order_relaxed);
  wake_ingress();
}

void request_shutdown(int) noexcept {
  shutdown_requested.store(true, std::memory_order_relaxed);
  wake_ingress();
}

}  // namespace

int SignalWakeFd() {
  // Handlers outlive any individual listener. Keep both ends until process
  // exit so a concurrent signal can never write to a recycled descriptor.
  static const int reader = [] {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    base::FileDescriptor input(fds[0]), output(fds[1]);
    for (int fd : fds) {
      if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return -1;
    }
    signal_writer.store(output.release(), std::memory_order_relaxed);
    return input.release();
  }();
  return reader;
}

void DrainSignalWake() {
  unsigned char bytes[256];
  const int fd = SignalWakeFd();
  if (fd < 0) return;
  while (read(fd, bytes, sizeof(bytes)) < 0 && errno == EINTR) {}
}

void InstallShutdownSignals() {
  signal(SIGPIPE, SIG_IGN);
  struct sigaction shutdown_action{};
  shutdown_action.sa_handler = request_shutdown;
  sigemptyset(&shutdown_action.sa_mask);
  sigaction(SIGINT, &shutdown_action, nullptr);
  sigaction(SIGTERM, &shutdown_action, nullptr);
  shutdown_action.sa_handler = request_reload;
  sigaction(SIGHUP, &shutdown_action, nullptr);
}

bool TakeCertificateReload() {
  return certificate_reload.exchange(false, std::memory_order_relaxed);
}

bool ShutdownRequested() { return shutdown_requested.load(std::memory_order_relaxed); }

void MarkShutdown() { request_shutdown(0); }

}  // namespace fortis::app
