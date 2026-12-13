// The container alone owns NET_ADMIN. No route, credential or endpoint arguments.
#include "tun_fixture.hpp"
#include <sys/wait.h>
#include <sys/prctl.h>
#include <linux/capability.h>
#include <sys/syscall.h>

namespace {
struct Child {
  int channel = -1;
  pid_t pid = -1;
  Child(const char* role, int udp, int tun) {
    int pair[2];
    require(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) == 0, "control");
    pid = fork();
    require(pid >= 0, "fork");
    if (!pid) {
      int sources[] = {udp, tun, pair[1]};
      for (auto& fd : sources)
        if ((fd = fcntl(fd, F_DUPFD_CLOEXEC, 10)) < 0) _exit(120);
      for (int i = 0; i < 3; ++i)
        if (dup2(sources[i], 3 + i) < 0) _exit(121);
      __user_cap_header_struct hdr{_LINUX_CAPABILITY_VERSION_3, 0};
      __user_cap_data_struct caps[2]{};
      if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || syscall(SYS_capset, &hdr, caps) || chdir(role)) _exit(122);
      execl("./../fortiswire", "fortiswire", role, nullptr);
      _exit(123);
    }
    close(pair[1]);
    channel = pair[0];
  }
  Child(const Child&) = delete;
  bool ready() {
    pollfd f{channel, POLLIN, 0};
    char c{};
    return poll(&f, 1, 6000) == 1 && recv(channel, &c, 1, 0) == 1 && c == 'R';
  }
  void activate() { require(send(channel, "G", 1, MSG_NOSIGNAL) == 1, "activation"); }
  int stop() {
    close(channel);
    int status = 0;
    auto id = waitpid(pid, &status, 0);
    bool exited = id == pid && WIFEXITED(status);
    pid = -1;
    return exited ? WEXITSTATUS(status) : -1;
  }
  ~Child() {
    if (pid > 0) stop();
  }
};
void trial(bool mismatch) {
  Tun left(1), right(2);
  Link link;
  Child server("server", link.b.fd(), right.fd());
  Child client("client", link.a.fd(), left.fd());
  if (mismatch) {
    require(!server.ready() && server.stop() == 1, "alternate pin accepted");
    require(client.ready() && client.stop() == 1, "other side did not fail closed");
    puts("FortisWire rejected a different same-name certificate");
    return;
  }
  require(client.ready() && server.ready(), "startup");
  Socket a, b;
  auto x = endpoint(a.fd(), 1), y = endpoint(b.fd(), 2);
  std::array<Byte, 1392> packet{}, received{};
  // An inner packet can arrive while approval is pending. It must stay queued.
  packet[0] = 42;
  require(sendto(a.fd(), packet.data(), 36, 0, reinterpret_cast<sockaddr*>(&y), sizeof(y)) == 36, "before activation");
  require(!b.readable(100), "forwarded before activation");
  client.activate();
  server.activate();
  require(b.readable(1000) && recv(b.fd(), received.data(), received.size(), MSG_TRUNC) == 36 &&
              !std::memcmp(packet.data(), received.data(), 36),
          "queued delivery");
  for (unsigned round = 0; round < 256; ++round) {
    auto& from = round % 2 ? a : b;
    auto& to = round % 2 ? b : a;
    auto& dest = round % 2 ? y : x;
    size_t length = round % 4 < 2 ? 36 : packet.size();
    for (size_t i = 0; i < length; ++i) packet[i] = Byte(i * 31 + round);
    require(sendto(from.fd(), packet.data(), length, 0, reinterpret_cast<sockaddr*>(&dest), sizeof(dest)) ==
                ssize_t(length),
            "send");
    require(to.readable(1000) && recv(to.fd(), received.data(), received.size(), MSG_TRUNC) == ssize_t(length) &&
                !std::memcmp(received.data(), packet.data(), length),
            "delivery");
  }
  require(client.stop() == 0 && server.stop() == 0, "shutdown");
  puts("FortisWire client and server verified 256 bidirectional packets, inner sizes 64 and 1420");
}
}  // namespace
int main(int argc, char** argv) {
  alarm(20);
  const char* lab = std::getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes") && argc == 2, "isolated lab only");
  check_namespace();
  trial(!strcmp(argv[1], "mismatch"));
}
