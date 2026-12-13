#include "tun_fixture.hpp"
#include "loopback.hpp"
#include <fstream>
#include <sys/wait.h>

namespace {
struct Peer {
  int channel;
  pid_t pid;

  Peer(const char* role, const char* local, const char* remote, int tun) {
    int pair[2];
    require(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0, "control socket");
    pid = fork();
    require(pid >= 0, "fork");
    if (!pid) {
      int fd = fcntl(tun, F_DUPFD, 10);
      if (fd < 0 || dup2(pair[1], 0) < 0 || dup2(pair[1], 1) < 0 || chdir(role)) _exit(120);
      execl("../fortis-link", "fortis-link", role, "127.0.0.1", local, "127.0.0.1", remote,
            std::to_string(fd).c_str(), nullptr);
      _exit(121);
    }
    close(pair[1]);
    channel = pair[0];
  }
  Peer(const Peer&) = delete;
  void expect(char value) {
    char actual{};
    pollfd f{channel, POLLIN, 0};
    require(poll(&f, 1, 7000) == 1 && read(channel, &actual, 1) == 1 && actual == value, "point phase");
  }
  void command(char value) {
    require(send(channel, &value, 1, MSG_NOSIGNAL) == 1, "point command");
  }
  bool joined() {
    int status{};
    auto id = waitpid(pid, &status, 0);
    pid = -1;
    return id > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
  }
  ~Peer() {
    close(channel);
    if (pid > 0) joined();
  }
};

void wait_for_server() {
  for (int attempt = 0; attempt < 100; ++attempt) {
    std::ifstream udp("/proc/net/udp");
    std::string line;
    while (std::getline(udp, line))
      if (line.find("0100007F:A028 0100007F:A029") != std::string::npos) return;
    usleep(20000);
  }
  throw std::runtime_error("server bind timeout");
}
}  // namespace

int main() {
  alarm(20);
  auto lab = getenv("FORTIS_DISPOSABLE_LAB");
  require(lab && !strcmp(lab, "yes"), "isolated lab only");
  check_namespace();
  Tun left(1), right(2);
  Peer server("server", "41000", "41001", right.fd());
  wait_for_server();
  Peer client("client", "41001", "41000", left.fd());
  server.expect('P');
  client.expect('P');
  Socket a, b;
  auto x = endpoint(a.fd(), 1), y = endpoint(b.fd(), 2);
  std::array<Byte, 1392> packet{}, received{};
  packet.fill(0xa5);
  auto transmit = [&](Socket& from, sockaddr_in& dest) {
    require(sendto(from.fd(), packet.data(), packet.size(), 0, reinterpret_cast<sockaddr*>(&dest),
                   sizeof(dest)) == ssize_t(packet.size()), "point send");
  };
  auto receive = [&](Socket& to) {
    require(to.readable(2000) && recv(to.fd(), received.data(), received.size(), MSG_TRUNC) ==
                ssize_t(packet.size()) && received == packet, "point delivery");
  };
  client.command('G');
  transmit(a, y);
  require(!b.readable(350), "one-sided activation");
  server.command('G');
  client.expect('R');
  server.expect('R');
  receive(b);
  packet.fill(0x5a);
  transmit(b, x);
  receive(a);
  client.command('X');
  require(client.joined() && server.joined(), "point shutdown");
  puts("FortisWire point verified mutual activation, full MTU and peer close");
}
