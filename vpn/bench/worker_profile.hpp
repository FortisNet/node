// Optional host-independent accounting for the two supervised Linux workers.
// These are /proc transfer counters, not counts of physical copies.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>
#include <fstream>
#include <linux/perf_event.h>
#include <sstream>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdexcept>

namespace vpn::lab {
class WorkerProfile {
  using Count = long long;
  struct Sample {
    Count reads{}, writes{}, input{}, output{}, voluntary{}, involuntary{};
  };
  struct Worker {
    std::string root;
    int cycles = -1;
    Sample before{};
    ~Worker() { if (cycles >= 0) close(cycles); }
    static Count field(const std::string& path, const std::string& key) {
      std::ifstream file(path);
      for (std::string line; std::getline(file, line);) {
        Count value;
        if (line.starts_with(key + ":") && std::istringstream(line.substr(key.size()+1)) >> value)
          return value;
      }
      throw std::runtime_error("Missing worker counter: " + key);
    }
    Sample read_sample() const {
      return {field(root+"io","syscr"), field(root+"io","syscw"), field(root+"io","rchar"),
              field(root+"io","wchar"), field(root+"status","voluntary_ctxt_switches"),
              field(root+"status","nonvoluntary_ctxt_switches")};
    }
    void start(pid_t pid) {
      root = "/proc/" + std::to_string(pid) + "/";
      before = read_sample();
      perf_event_attr attr{};
      attr.size = sizeof(attr);
      attr.type = PERF_TYPE_HARDWARE;
      attr.config = PERF_COUNT_HW_CPU_CYCLES;
      attr.exclude_hv = 1;
      cycles = syscall(SYS_perf_event_open, &attr, pid, -1, -1, PERF_FLAG_FD_CLOEXEC);
      if (cycles < 0) std::perror("worker CPU cycles unavailable");
    }
  } workers[2];
  bool enabled;
 public:
  explicit WorkerProfile(const char* mode)
      : enabled(std::getenv("FW_WORKER_PROFILE") &&
                std::string(std::getenv("FW_WORKER_PROFILE"))=="1" && std::string(mode)=="fortiswire") {
    if (!enabled) return;
    std::ifstream children("/proc/thread-self/children");
    pid_t pid;
    for (auto& w : workers) {
      if (!(children >> pid)) throw std::runtime_error("expected two supervised workers");
      w.start(pid);
    }
    if (children >> pid) throw std::runtime_error("unexpected additional child");
  }
  void finish(int trial, const char* kind, int size, int width, int packets) {
    if (!enabled) return;
    Sample sum{};
    Count cycles = 0;
    for (auto& w : workers) {
      Count value{};
      if (cycles < 0 || w.cycles < 0 || read(w.cycles,&value,sizeof(value)) != sizeof(value) || value <= 0)
        cycles = -1;
      else cycles += value;
      const auto after = w.read_sample();
      sum.reads += after.reads - w.before.reads;
      sum.writes += after.writes - w.before.writes;
      sum.input += after.input - w.before.input;
      sum.output += after.output - w.before.output;
      sum.voluntary += after.voluntary - w.before.voluntary;
      sum.involuntary += after.involuntary - w.before.involuntary;
    }
    std::fprintf(stderr,"workers,%d,%s,%d,%d,%d,%lld,%lld,%lld,%lld,%lld,%lld,%lld\n",
      trial,kind,size,width,packets,sum.reads,sum.writes,sum.input,sum.output,
      sum.voluntary,sum.involuntary,cycles);
  }
};
}
