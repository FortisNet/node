// When the HTTP worker pool grows and shrinks (src/app/http_worker_scaling.h).
// The scaler takes the pool's counts and the time as arguments, so every case
// here is a sequence of numbers: no thread, no sleep.
#include "http_worker_scaling.h"

#include <stdio.h>

namespace {
using fortis::app::HttpWorkerScaler;

int failures = 0;

void check(bool condition, const char* label) {
  if (!condition) {
    fprintf(stderr, "FAIL: %s\n", label);
    ++failures;
  }
}

HttpWorkerScaler Scaler(size_t minimum, size_t maximum, uint64_t idle_ms, uint64_t now) {
  HttpWorkerScaler scaler;
  scaler.Configure({minimum, maximum, idle_ms}, now);
  return scaler;
}

void MinimumThatSufficesNeverGrows() {
  const HttpWorkerScaler scaler = Scaler(4, 16, 30000, 0);
  check(!scaler.ShouldGrow(4, 0, 1), "one request, four idle workers");
  check(!scaler.ShouldGrow(4, 3, 1), "the last idle worker takes the request");
  check(!scaler.ShouldGrow(4, 0, 4), "four requests, four idle workers");
  check(!scaler.ShouldGrow(4, 4, 0), "all busy but nothing waits");
}

void BacklogGrowsOneWorkerPerWaitingRequest() {
  const HttpWorkerScaler scaler = Scaler(4, 16, 30000, 0);
  check(scaler.ShouldGrow(4, 4, 1), "a request waits and every worker is busy");
  check(scaler.ShouldGrow(4, 3, 2), "two requests wait for one idle worker");
  // A worker that was just started is idle until it takes its request.
  check(!scaler.ShouldGrow(5, 4, 1), "the started worker covers the waiting request");
  check(scaler.ShouldGrow(5, 4, 2), "the next waiting request starts the next worker");
  check(scaler.ShouldGrow(4, 9, 1), "an impossible busy count is treated as no idle worker");
}

void GrowthStopsAtTheMaximum() {
  const HttpWorkerScaler scaler = Scaler(4, 6, 30000, 0);
  check(scaler.ShouldGrow(5, 5, 3), "below the maximum");
  check(!scaler.ShouldGrow(6, 6, 100), "at the maximum, whatever waits");
  const HttpWorkerScaler fixed = Scaler(4, 4, 30000, 0);
  check(!fixed.ShouldGrow(4, 4, 100), "the default maximum equals the minimum: a fixed pool");
  const HttpWorkerScaler inverted = Scaler(4, 2, 30000, 0);
  check(inverted.maximum() == 4 && !inverted.ShouldGrow(4, 4, 1), "a maximum below the minimum is the minimum");
}

void UnusedWorkersRetireAfterTheIdleTime() {
  HttpWorkerScaler scaler = Scaler(4, 16, 30000, 1000);
  // A burst at t=1000 needed eight workers; then the load fell to two.
  scaler.Observe(8, 8, 0);
  check(scaler.TakeRetirements(8, 2, 0, 1001) == 0, "the window has just begun");
  check(scaler.TakeRetirements(8, 2, 0, 30999) == 0, "one millisecond before the idle time");
  // The first window saw no spare worker (the burst), so it retires none
  // and the next window starts at its end.
  check(scaler.TakeRetirements(8, 2, 0, 31000) == 0, "the burst was inside this window");
  check(scaler.NextReviewMs() == 61000, "the next window lasts the idle time again");
  check(scaler.TakeRetirements(8, 2, 0, 60999) == 0, "the second window is not over");
  check(scaler.TakeRetirements(8, 2, 0, 61000) == 4, "six were spare for a whole window; four are above the minimum");
  check(scaler.TakeRetirements(4, 2, 0, 200000) == 0, "the minimum never retires");
}

void OnlyWorkersSpareForTheWholeWindowRetire() {
  HttpWorkerScaler scaler = Scaler(4, 16, 30000, 0);
  scaler.Observe(10, 10, 0);
  check(scaler.TakeRetirements(10, 0, 0, 30000) == 0, "close the window of the burst");
  // In the next window the load once needed seven workers at the same time.
  scaler.Observe(10, 5, 2);
  scaler.Observe(10, 1, 0);
  check(scaler.TakeRetirements(10, 0, 0, 60000) == 3, "three workers were never needed");
  // A window in which a request had to wait retires nobody.
  scaler.Observe(7, 7, 1);
  check(scaler.TakeRetirements(7, 0, 0, 90000) == 0, "every worker was needed once");
  check(scaler.TakeRetirements(7, 0, 0, 120000) == 3, "a quiet window retires down to the minimum");
}

void WorkBeforeTheReviewKeepsItsWorkers() {
  HttpWorkerScaler scaler = Scaler(4, 16, 30000, 0);
  scaler.Observe(6, 6, 0);
  check(scaler.TakeRetirements(6, 0, 0, 30000) == 0, "close the window of the burst");
  // Requests are queued when the review happens: they need the idle workers.
  check(scaler.TakeRetirements(6, 4, 2, 60000) == 0, "queued requests use the idle workers");
  check(scaler.TakeRetirements(6, 4, 1, 90000) == 0, "the window before saw no spare worker");
  check(scaler.TakeRetirements(6, 4, 1, 120000) == 1, "one worker stayed spare for a whole window");
}

void AClockThatStepsBackRetiresNobody() {
  HttpWorkerScaler scaler = Scaler(4, 16, 30000, 50000);
  check(scaler.TakeRetirements(8, 0, 0, 10000) == 0, "a time before the window start is not a full window");
  check(scaler.TakeRetirements(8, 0, 0, 80000) == 4, "the window still ends at its own deadline");
}
}  // namespace

int main() {
  MinimumThatSufficesNeverGrows();
  BacklogGrowsOneWorkerPerWaitingRequest();
  GrowthStopsAtTheMaximum();
  UnusedWorkersRetireAfterTheIdleTime();
  OnlyWorkersSpareForTheWholeWindowRetire();
  WorkBeforeTheReviewKeepsItsWorkers();
  AClockThatStepsBackRetiresNobody();
  if (failures) return 1;
  printf("http_worker_scaling_test: all passed\n");
  return 0;
}
