#include "sandbox_control.h"
#include "sandbox_app.h"
#include "sandbox_socket.h"
#include "file_descriptor.h"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace fortis::operations {
namespace {
void Require(bool value) {
  if (!value) throw std::runtime_error("sandbox control refused");
}
std::string ReadSpec(const char* path) {
  base::FileDescriptor input(open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
  struct stat info {};
  Require(input.get() >= 0 && fstat(input.get(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0 &&
          info.st_size <= static_cast<off_t>(codec::sandbox::kRequestLimit));
  std::string data(static_cast<size_t>(info.st_size), '\0');
  size_t received = 0;
  while (received < data.size()) {
    const ssize_t n = read(input.get(), data.data() + received, data.size() - received);
    if (n < 0 && errno == EINTR) continue;
    Require(n > 0);
    received += static_cast<size_t>(n);
  }
  char extra = 0;
  Require(read(input.get(), &extra, 1) == 0);
  return data;
}
}  // namespace
std::optional<int> SandboxControlMain(int argc, char** argv) {
  if (argc < 2 || std::string_view(argv[1]) != "sandbox") return std::nullopt;
  try {
    using codec::sandbox::Operation;
    Require(argc >= 4 && argc <= 7);
    const std::string_view verb(argv[3]);
    if (verb == "call") {
      // One request to a job's application, as the node's routes will send
      // it: `call JOB METHOD PATH`. The reply is printed as the application
      // wrote it. The application's sockets are beside the broker's.
      Require(argc == 7);
      const std::string_view socket(argv[2]), method(argv[5]), target(argv[6]);
      const auto slash = socket.rfind('/');
      Require(slash != std::string_view::npos && slash > 0 && !method.empty() && method.size() <= 8 &&
              method.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == std::string_view::npos && !target.empty() &&
              target.front() == '/' && target.size() <= 2048 &&
              target.find_first_of(" \r\n\t") == std::string_view::npos);
      const auto request = std::string(method) + ' ' + std::string(target) +
                           " HTTP/1.1\r\nHost: app\r\nConnection: close\r\nFortis-Caller: local\r\n\r\n";
      const auto reply = sandbox::AppExchange(
          std::string(socket.substr(0, slash)) + '/' + std::string(sandbox::kEndpointDirectory), argv[4], request,
          512 * 1024, std::chrono::steady_clock::now() + std::chrono::seconds(10));
      (void)std::fwrite(reply.data(), 1, reply.size(), stdout);
      return 0;
    }
    Operation operation{};
    std::string payload;
    if (verb == "features") {
      Require(argc == 4);
      operation = Operation::Features;
      payload = "features";
    } else if (verb == "output" || verb == "extend") {
      // Output reads from a stream position (0 when absent); extend sets the
      // job's whole time limit in seconds, counted from its start.
      Require(argc == 6 || (verb == "output" && argc == 5));
      operation = verb == "output" ? Operation::Output : Operation::Extend;
      payload = std::string(argv[4]) + ' ' + (argc == 6 ? argv[5] : "0");
    } else {
      Require(argc == 5);
      if (verb == "start") operation = Operation::Start;
      else if (verb == "status") operation = Operation::Status;
      else if (verb == "stop") operation = Operation::Stop;
      else if (verb == "remove") operation = Operation::Remove;
      else Require(false);
      payload = operation == Operation::Start ? ReadSpec(argv[4]) : std::string(argv[4]);
    }
    const auto reply = sandbox::Request(argv[2], operation, payload);
    (void)std::fwrite(reply.payload.data(), 1, reply.payload.size(), stdout);
    // An output reply is a status line followed by the job's own bytes, which
    // are printed as they are; every other reply is one line.
    if (operation != Operation::Output || reply.code != codec::sandbox::ReplyCode::Ok) (void)std::fputc('\n', stdout);
    return reply.code == codec::sandbox::ReplyCode::Ok || reply.code == codec::sandbox::ReplyCode::Accepted ? 0 : 1;
  } catch (const std::exception&) {
    (void)std::fputs("sandbox control unavailable or invalid local request\n", stderr);
    return 2;
  }
}
}  // namespace fortis::operations
