#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

#include "file_descriptor.h"
#include "registration.h"

namespace registration {
namespace {
string Trusted(const char* path, size_t limit) {
  fortis::base::FileDescriptor fd(
      open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
  struct stat st{};
  if (fd.get() < 0 || fstat(fd.get(), &st) || !S_ISREG(st.st_mode) ||
      st.st_uid || (st.st_mode & 0022) || st.st_size < 0 ||
      static_cast<uint64_t>(st.st_size) > limit)
    return {};
  string data(static_cast<size_t>(st.st_size), '\0');
  size_t pos = 0;
  while (pos < data.size()) {
    auto n = read(fd.get(), data.data() + pos, data.size() - pos);
    if (n <= 0) return {};
    pos += n;
  }
  char extra;
  if (read(fd.get(), &extra, 1) != 0) return {};
  return data;
}
Hardware Capacity() {
  Hardware h;
#if defined(__x86_64__)
  h.architecture = "amd64";
#elif defined(__aarch64__)
  h.architecture = "arm64";
#endif
  auto count = sysconf(_SC_NPROCESSORS_ONLN);
  if (count > 0) h.cpus = count;
  std::ifstream cpu("/proc/cpuinfo");
  for (string line; std::getline(cpu, line);) {
    if (!line.starts_with("model name")) continue;
    auto sep = line.find(':');
    if (sep == line.npos) continue;
    std::istringstream fields(line.substr(sep + 1));
    for (string word; fields >> word;) {
      if (!h.model.empty()) h.model += ' ';
      h.model += word;
    }
    break;
  }
  std::ifstream mem("/proc/meminfo");
  string field, unit;
  uint64_t kb = 0;
  if (mem >> field >> kb >> unit && field == "MemTotal:" && unit == "kB")
    h.memory = kb / 1024;
  struct statvfs disk{};
  if (statvfs("/var/lib/fortis", &disk) == 0 && disk.f_frsize &&
      disk.f_blocks <= UINT64_MAX / disk.f_frsize)
    h.storage = disk.f_blocks * disk.f_frsize / (1024 * 1024);
  return h;
}
}  // namespace
Facts Sample() {
  struct stat marker{}, driver{};
  if (lstat("/etc/fortis/fortiswire.enabled", &marker) ||
      !S_ISREG(marker.st_mode) || marker.st_uid || (marker.st_mode & 0022))
    throw std::runtime_error("disabled");
  Facts f;
  f.config = Trusted("/etc/fortis/registration.json", 1024);
  f.image = Trusted("/etc/fortis-image", 16384);
  f.manifest = Trusted("/var/lib/fortis/state/app/current/manifest", 16384);
  f.gateway = Trusted("/var/lib/fortis/fortiswire/gateway.conf", 8192);
  f.driver =
      lstat("/dev/fortiswire-gateway", &driver) == 0 && S_ISCHR(driver.st_mode);
  f.health = Trusted("/run/fortiswire-health.json", 512);
  std::ifstream("/proc/sys/kernel/osrelease") >> f.kernel;
  f.hardware = Capacity();
  f.observation = Trusted("/run/fortis-observation", 512);
  return f;
}
}  // namespace registration
