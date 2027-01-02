#include <unistd.h>

#include <chrono>
#include <csignal>
#include <ctime>
#include <fstream>
#include <iostream>
#include <thread>

#include "registration.h"

namespace registration {
class Agent {
  Times last{};
  string did, epoch;
  bool advertised = false;

 public:
  string Tick(int& interval) {
    string line;
    std::getline(std::ifstream("/proc/stat"), line);
    auto current = Cpu(line);
    auto load = Load(last, current);
    last = current;
    auto facts = Sample();
    if (did.empty()) did = Identify(socketPath).did;
    auto now = std::time(nullptr);
    auto report =
        Compose(facts, did, epoch.empty() ? string(32, '0') : epoch, now, load);
    if (!report.ready && !advertised) return "waiting for gateway health";
    if (epoch.empty()) {
      epoch = Exchange({});
      report = Compose(facts, did, epoch, std::time(nullptr), load);
    }
    interval = report.refreshSeconds;
    auto payload = Sign(socketPath, report);
    if (report.ready) advertised = true;
    auto code = Exchange(payload);
    if (code == "403") {
      epoch.clear();
      did.clear();
    }
    if (code == "204" && !report.ready) {
      advertised = false;
      return "withdrawn";
    }
    return "HTTP " + code;
  }
};
}  // namespace registration
int main(int argc, char** argv) try {
  using namespace registration;
  std::signal(SIGPIPE, SIG_IGN);
  if (argc == 2 && string_view(argv[1]) == "identity") {
    auto id = Identify(socketPath);
    std::cout << R"({"did":")" << id.did << R"(","publicIdentity":")"
              << Base64(id.bundle) << R"("})" << '\n';
    return std::cout.good() ? 0 : 1;
  }
  if (argc != 1 || geteuid() != 0) return 2;
  Agent agent;
  string previous;
  for (;;) {
    const auto start = std::chrono::steady_clock::now();
    int interval = 10;
    string status;
    // Init restarts the service if keyd or the network stops responding.
    alarm(15);
    try {
      status = agent.Tick(interval);
    } catch (const std::exception& e) {
      status = e.what();
    }
    alarm(0);
    if (status != previous) {
      std::cerr << "registration: " << status << '\n';
      previous = status;
    }
    std::this_thread::sleep_until(start + std::chrono::seconds(interval));
  }
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
