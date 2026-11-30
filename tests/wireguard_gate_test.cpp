// Admission to the WireGuard host helper (src/operations/wireguard_gate.h):
// how many HTTP workers a helper that stopped answering can hold, and which
// request may end the pause. Time is a number the test sets.
#include "wireguard_gate.h"

#include <atomic>
#include <stdio.h>
#include <thread>
#include <vector>

namespace {
using fortis::operations::WireGuardGate;
using Outcome = WireGuardGate::Outcome;

int failures = 0;

void check(bool condition, const char* label) {
  if (!condition) {
    fprintf(stderr, "FAIL: %s\n", label);
    ++failures;
  }
}

void HealthyHelperAdmitsUpToTheLimit() {
  WireGuardGate gate;
  const auto first = gate.Enter(1000), second = gate.Enter(1000), third = gate.Enter(1000);
  check(first.admitted && second.admitted && !first.probe, "two requests wait for the helper");
  check(!third.admitted, "a third concurrent request is refused, it does not wait");
  gate.Leave(first, Outcome::kAnswered, 1005);
  const auto fourth = gate.Enter(1005);
  check(fourth.admitted, "a finished request frees its place");
  gate.Leave(second, Outcome::kAnswered, 1006);
  gate.Leave(fourth, Outcome::kAnswered, 1007);
  gate.Leave(third, Outcome::kAnswered, 1008);  // Not admitted: must change nothing.
  check(gate.Enter(1009).admitted && gate.Enter(1009).admitted && !gate.Enter(1009).admitted,
        "leaving without a pass does not free a place");
}

void StalledHelperHoldsFewWorkers() {
  WireGuardGate gate;
  // The helper stops answering. Two requests are already waiting.
  const auto a = gate.Enter(0), b = gate.Enter(0);
  check(!gate.Enter(100).admitted, "the initial stall holds two workers, not all of them");
  gate.Leave(b, Outcome::kTimedOut, 750);
  check(!gate.Enter(751).admitted, "requests are refused during the pause");
  // The other waiting request was answered late. That is old news.
  gate.Leave(a, Outcome::kAnswered, 760);
  check(!gate.Enter(761).admitted, "an answer to an older request does not end the pause");
  check(!gate.Enter(2749).admitted, "the pause lasts its full length");
  // The pause is over: exactly one request tries the helper.
  const auto probe = gate.Enter(2750);
  check(probe.admitted && probe.probe, "one request probes after the pause");
  check(!gate.Enter(2751).admitted && !gate.Enter(3000).admitted, "nobody else waits while the probe is out");
  gate.Leave(probe, Outcome::kTimedOut, 3500);
  check(!gate.Enter(3501).admitted && !gate.Enter(5499).admitted, "a failed probe starts a new pause");
  const auto again = gate.Enter(5500);
  check(again.probe, "the next probe follows the new pause");
  gate.Leave(again, Outcome::kAnswered, 5510);
  const auto normal = gate.Enter(5511);
  check(normal.admitted && !normal.probe, "an answered probe reopens the gate");
  gate.Leave(normal, Outcome::kAnswered, 5512);
}

void MissingSocketStartsNoPause() {
  WireGuardGate gate;
  const auto pass = gate.Enter(0);
  gate.Leave(pass, Outcome::kNotSent, 1);
  check(gate.Enter(2).admitted, "a request that failed at once starts no pause");
  // A probe that finds no socket (the helper is restarting) reopens the gate:
  // such requests fail at once and hold no worker.
  WireGuardGate stalled;
  stalled.Leave(stalled.Enter(0), Outcome::kTimedOut, 750);
  const auto probe = stalled.Enter(2750);
  stalled.Leave(probe, Outcome::kNotSent, 2751);
  check(stalled.Enter(2752).admitted, "a probe without a socket ends the pause");
}

void ConcurrentCallersNeverExceedTheLimit() {
  for (int round = 0; round < 200; ++round) {
    WireGuardGate gate;
    std::atomic<int> admitted{0}, probes{0};
    if (round % 2) gate.Leave(gate.Enter(0), Outcome::kTimedOut, 0);  // Odd rounds start after a pause.
    std::vector<std::thread> threads;
    threads.reserve(8);
    for (int i = 0; i < 8; ++i)
      threads.emplace_back([&] {
        const auto pass = gate.Enter(WireGuardGate::kPauseMs);
        admitted += pass.admitted;
        probes += pass.probe;
      });
    for (auto& thread : threads) thread.join();
    if (round % 2) check(admitted == 1 && probes == 1, "exactly one of eight callers probes");
    else check(admitted == WireGuardGate::kMaxInFlight && probes == 0, "exactly two of eight callers wait");
  }
}
}  // namespace

int main() {
  try {
    HealthyHelperAdmitsUpToTheLimit();
    StalledHelperHoldsFewWorkers();
    MissingSocketStartsNoPause();
    ConcurrentCallersNeverExceedTheLimit();
  } catch (...) {
    // Starting a thread can fail on a host without resources.
    fprintf(stderr, "FAIL: unexpected exception\n");
    return 1;
  }
  if (failures) return 1;
  printf("wireguard_gate_test: all passed\n");
  return 0;
}
