#include "fake_seams.h"
#include "kv_expiry_sweeper.h"
#include "unit_test_support.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>

namespace {
using namespace fortis::storage;
using fortis::testing::ManualClock;
using fortis::testing::Require;
using namespace std::chrono_literals;

struct MaintenanceProbe {
  KvStore* expected_store = nullptr;
  size_t calls = 0;
  bool correct_store = true;
  std::array<size_t, 2> sizes{};
  std::array<int64_t, 2> times{};

  static size_t Run(void* context, KvStore& kv, int64_t now_ms, const KvExpirySweeper&) {
    auto& probe = *static_cast<MaintenanceProbe*>(context);
    probe.correct_store = probe.correct_store && &kv == probe.expected_store;
    if (probe.calls < probe.sizes.size()) {
      probe.sizes[probe.calls] = kv.Size();
      probe.times[probe.calls] = now_ms;
    }
    ++probe.calls;
    return 3;
  }
};

void wait_for_ticks(const KvExpirySweeper& sweeper, uint64_t count) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (sweeper.ticks() < count && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(1ms);
  Require(sweeper.ticks() >= count, "sweeper did not reach the expected tick");
}

void expires_in_bounded_batches_and_persists() {
  constexpr int64_t now = 1000;
  constexpr size_t expired = KvExpirySweeper::kLimit + 1;
  fortis::testing::TemporaryKv fixture;
  ManualClock clock(now);
  MaintenanceProbe probe{&fixture.kv};
  MaintenanceProbe ignored{&fixture.kv};

  std::array<std::array<char, 32>, expired> keys{};
  std::array<KvMutation, expired + 2> mutations{};
  for (size_t i = 0; i < expired; ++i) {
    std::snprintf(keys[i].data(), keys[i].size(), "expired-%zu", i);
    mutations[i] = {keys[i].data(), "x", 1, now, false};
  }
  mutations[expired] = {"future", "next", 4, now + 1, false};
  mutations[expired + 1] = {"permanent", "keep", 4, 0, false};
  Require(fixture.kv.Write(mutations.data(), mutations.size()), "seed expiry and live records");

  KvExpirySweeper sweeper;
  Require(!sweeper.Start(&fixture.kv, 0, &clock), "zero interval refused");
  sweeper.Stop();
  sweeper.SetMaintenance(MaintenanceProbe::Run, &probe);
  sweeper.SetCompactionPolicy({}, false);
  Require(sweeper.Start(&fixture.kv, 5, &clock), "start expiry worker");
  Require(sweeper.Start(nullptr, 60000), "start is idempotent while running");
  sweeper.SetMaintenance(MaintenanceProbe::Run, &ignored);
  wait_for_ticks(sweeper, 2);
  sweeper.Stop();
  Require(sweeper.stopping(), "stop published");
  Require(sweeper.swept() == expired && sweeper.compaction_ticks() == 0, "only expired rows were removed");
  Require(probe.correct_store && ignored.calls == 0, "running worker retained its original dependencies");
  Require(probe.sizes == std::array<size_t, 2>{3, 2}, "hook observes the bounded sweep before maintenance");
  Require(probe.times == std::array<int64_t, 2>{now, now}, "hook receives the injected time");
  Require(sweeper.maintained() == 3 * probe.calls && probe.calls == sweeper.ticks(), "maintenance accounting");

  fixture.kv.Close();
  Require(fixture.kv.Open(fixture.directory.path()), "reopen after expiry maintenance");
  char value[8];
  size_t length = 0;
  // Read before expiry so the assertion distinguishes a deletion from read-time expiry filtering.
  Require(fixture.kv.Size() == 2 &&
              fixture.kv.GetStatus(keys.front().data(), now - 1, value, sizeof(value), &length) ==
                  KvReadStatus::Missing,
          "physical deletes survived a reopen");
  Require(fixture.kv.Get("future", now, value, sizeof(value), &length) &&
              std::string_view(value, length) == "next",
          "later expiry survived");
  Require(fixture.kv.Get("permanent", now, value, sizeof(value), &length) &&
              std::string_view(value, length) == "keep",
          "unexpiring record survived");
}

void skips_maintenance_until_store_is_ready() {
  KvStore store;
  MaintenanceProbe probe{&store};
  KvExpirySweeper sweeper;
  sweeper.SetMaintenance(MaintenanceProbe::Run, &probe);
  Require(sweeper.Start(&store, 5), "start with unopened store");
  wait_for_ticks(sweeper, 1);
  sweeper.Stop();
  Require(probe.calls == 0 && sweeper.swept() == 0 && sweeper.maintained() == 0 &&
              sweeper.compaction_ticks() == 0,
          "unavailable KV performs no work");
}

void compaction_metrics_respect_capacity() {
  KvCompactionStats stats{};
  stats.file_bytes = 1234;
  stats.blocked_low_disk = true;
  stats.directory_sync_pending = true;
  std::array<char, kKvCompactionMetricsMaxBytes> output{"prefix\n"};
  constexpr size_t prefix = 7;
  size_t length = prefix;
  Require(!AppendKvCompactionMetrics(stats, nullptr, output.size(), &length), "null buffer rejected");
  Require(!AppendKvCompactionMetrics(stats, output.data(), output.size(), nullptr), "null length rejected");
  Require(!AppendKvCompactionMetrics(stats, output.data(), prefix - 1, &length), "invalid offset rejected");
  Require(!AppendKvCompactionMetrics(stats, output.data(), prefix + 8, &length), "short buffer rejected");
  Require(length == prefix && std::string_view(output.data()) == "prefix\n", "prefix preserved after refusal");
  Require(AppendKvCompactionMetrics(stats, output.data(), output.size(), &length), "metrics fit");
  const std::string_view metrics(output.data(), length);
  Require(metrics.starts_with("prefix\n") &&
              metrics.contains("fortis_kv_file_bytes 1234\n") &&
              metrics.contains("fortis_kv_compaction_blocked_low_disk 1\n") &&
              metrics.ends_with("fortis_kv_directory_sync_pending 1\n"),
          "metric values and formatting");
}
}  // namespace

int main() {
  fortis::testing::UnitSuite suite;
  suite.Run("bounded durable expiration and maintenance lifecycle", expires_in_bounded_batches_and_persists);
  suite.Run("maintenance skips unavailable KV", skips_maintenance_until_store_is_ready);
  suite.Run("compaction metrics capacity and values", compaction_metrics_respect_capacity);
  return suite.Finish("kv_expiry_sweeper_test");
}
