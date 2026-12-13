#pragma once
#include "activation.hpp"
#include "loopback.hpp"
#include <sched.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <linux/capability.h>
#include <sys/syscall.h>

namespace vpn::lab {
struct Child {
  int channel = -1;
  pid_t pid = -1;
  Child(const char* role, int udp, int tun, int cpu = -1, const char* policy = nullptr) {
    int pair[2];
    require(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) == 0, "control");
    pid = fork();
    require(pid >= 0, "fork");
    if (!pid) {
      if (cpu >= 0) {
        cpu_set_t mask;
        CPU_ZERO(&mask);
        CPU_SET(cpu, &mask);
        if (sched_setaffinity(0, sizeof(mask), &mask) != 0) _exit(124);
      }
      int sources[] = {udp, tun, pair[1]};
      for (auto& fd : sources)
        if ((fd = fcntl(fd, F_DUPFD_CLOEXEC, 10)) < 0) _exit(120);
      for (int i = 0; i < 3; ++i)
        if (dup2(sources[i], 3 + i) < 0) _exit(121);
      __user_cap_header_struct hdr{_LINUX_CAPABILITY_VERSION_3, 0};
      __user_cap_data_struct caps[2]{};
      if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || syscall(SYS_capset, &hdr, caps) || chdir(role)) _exit(122);
      execl("../fortiswire", "fortiswire", role, policy, nullptr);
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
  void activate(Steady::time_point expiry) {
    auto command = grant(expiry);
    require(send(channel, command.data(), command.size(), MSG_NOSIGNAL) == ssize_t(command.size()), "dated activation");
  }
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
}  // namespace vpn::lab
