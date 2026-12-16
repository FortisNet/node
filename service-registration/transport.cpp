#include <grp.h>
#include <sys/wait.h>

#include <array>
#include <cstring>
#include <stdexcept>

#include "file_descriptor.h"
#include "outbound_https.h"
#include "registration.h"

namespace registration {
namespace {
string Request(string_view body) {
  using namespace fortis::http;
  OutboundRequest req;
  req.host = "vpn.fortisnet.io";
  req.path = "/api/nodes";
  req.ca_file = "/etc/ssl/certs/ca-certificates.crt";
  req.user_agent = "FortisNet-Service/1";
  req.timeout_ms = 5000;
  req.reuse_connection = false;
  std::array<unsigned char, 1024> reply{};
  req.max_response_bytes = reply.size();
  if (body.empty()) {
    req.header_count = 1;
    std::strcpy(req.headers[0].name, "X-Fortis-Challenge");
    std::strcpy(req.headers[0].value, "1");
  } else {
    req.method = OutboundMethod::kPostBinary;
    req.path = "/api/nodes/register";
    std::strcpy(req.content_type, "application/vnd.fortis.service+json");
    req.body = reinterpret_cast<const unsigned char*>(body.data());
    req.body_length = body.size();
  }
  if (!OutboundHttpsInitialize()) return {};
  auto response = OutboundHttpsRequest(req, reply.data(), reply.size());
  if (response.error != OutboundError::kNone) return {};
  if (!body.empty()) return std::to_string(response.status);
  if (response.status != 200 || response.body_length != 32) return {};
  return string(reinterpret_cast<char*>(reply.data()), 32);
}
}  // namespace
// Single-threaded parent. No keyd connection or host file is open across
// fork. Only the child initializes TLS, after dropping all group privileges.
string Exchange(string_view body) {
  int fds[2];
  if (pipe(fds) != 0) throw std::runtime_error("transport pipe");
  fortis::base::FileDescriptor reader(fds[0]), writer(fds[1]);
  auto pid = fork();
  if (pid < 0) throw std::runtime_error("transport fork");
  if (pid == 0) {
    reader.reset();
    alarm(6);
    if (setgroups(0, nullptr) || setgid(10009) || setuid(10009) ||
        geteuid() != 10009)
      _exit(1);
    try {
      auto response = Request(body);
      if (response.empty() || response.size() > 32 ||
          write(writer.get(), response.data(), response.size()) !=
              static_cast<ssize_t>(response.size()))
        _exit(1);
      _exit(0);
    } catch (...) {
      _exit(1);
    }
  }
  writer.reset();
  int status = 0;
  while (waitpid(pid, &status, 0) < 0)
    if (errno != EINTR) throw std::runtime_error("transport wait");
  char reply[33];
  auto size = read(reader.get(), reply, sizeof reply);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || size <= 0)
    throw std::runtime_error("directory unavailable");
  string value(reply, static_cast<size_t>(size));
  if (body.empty() ? !Hex(value, 32)
                   : (value.size() != 3 ||
                      value.find_first_not_of("0123456789") != value.npos))
    throw std::runtime_error("invalid directory response");
  return value;
}
}  // namespace registration
