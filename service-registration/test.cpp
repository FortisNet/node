#include <cassert>
#include <ctime>
#include <fstream>
#include <iostream>
#include <thread>

#include "registration.h"
using namespace registration;
static Facts SampleHost(int64_t now) {
  return {
      R"({"id":"lon-test-01","country":"GB","region":"England","city":"London"})",
      "image=fortis-node-os\norchestrator=v0.9.0\nnode=0.0.1\n",
      "version=0.0.10\n",
      "paid-exit 138.68.172.190 roam roam roam roam roam roam roam roam",
      "6.18.66",
      R"({"checkedAt":)" + std::to_string(now - 1) +
          R"(,"gateway":true,"forwarding":true,"dns":true,"exit":true,"availableSlots":2})",
      {"amd64", "AMD EPYC", 2, 960, 24000},
      true};
}
int main(int argc, char** argv) {
  assert(Supported("0.9.0") && Supported("0.10.0") && Supported("1.0.0"));
  for (auto v :
       {"0.8.99", "0.9", "00.9.0", "0.9.0-rc", "0.9.0+test", "65536.0.0"})
    assert(!Supported(v));
  auto t = Cpu("cpu 1 2 3 4 5 6 7 8 9 10");
  assert(t.total == 36 && t.idle == 9 && Load(t, {136, 85}) == 24 &&
         !Load({}, t) && !Load(t, t));
  string did = "did:fortis:pq2:" + string(128, 'a'), epoch(32, 'a');
  auto f = SampleHost(100);
  auto observed = SampleHost(905);
  observed.observation = "900 600 25 3 8 10 11 12 13 0 0 1 0 64 2 1 1 0 0 0 58 29 1 5 44 0 0 0 0";
  assert(Compose(observed, did, epoch, 905, 24).message.contains("hostMetrics"));
  for (const auto& invalid :
       {observed.observation + " 1", string("900 600 25 3 8 10 11 12 13 0 0 1 0 64 2 1 1 0 0 0 58 1 4 5 44 0 0 0 0"),
        string("900 600"), string("800") + observed.observation.substr(3)}) {
    auto bad = observed;
    bad.observation = invalid;
    auto report = Compose(bad, did, epoch, 905, 24);
    assert(report.ready && !report.message.contains("hostMetrics"));
  }
  auto tokenHost = f;
  tokenHost.gateway.replace(0, 9, "token-exit");
  assert(Compose(tokenHost, did, epoch, 100, 24).ready);
  // SampleHost(100) was checked at 99. A late reading must trigger a
  // faster recheck, never an extension of the signed readiness deadline.
  for (int age = 1; age <= 20; ++age) {
    const auto report = Compose(f, did, epoch, 99 + age, 24);
    assert(report.ready == (age < 20));
    const int expected = age <= 6 || age >= 20 ? 10 : age >= 11 ? 5 : 16 - age;
    assert(report.refreshSeconds == expected);
  }
  assert(Compose(f, did, epoch, 100, 24).ready &&
         !Compose(f, did, epoch, 119, 24).ready);
  for (int i = 0; i < 6; ++i) {
    auto bad = f;
    switch (i) {
      case 0:
        bad.driver = false;
        break;
      case 1:
        bad.image = "image=fortis-node-os\norchestrator=0.8.9";
        break;
      case 2:
        bad.manifest.clear();
        break;
      case 3:
        bad.gateway = "private 138.68.172.190 roam";
        break;
      case 4:
        bad.gateway = "paid-exit 10.1.1.1 roam";
        break;
      case 5:
        bad.config = "{}";
        break;
    }
    try {
      Compose(bad, did, epoch, 100, 24);
      assert(false);
    } catch (const std::runtime_error&) {
    }
  }
  for (
      auto health :
      {"", "{}",
       R"({"checkedAt":100,"gateway":false,"forwarding":true,"dns":true,"exit":true,"availableSlots":2})",
       R"({"checkedAt":100,"gateway":true,"forwarding":true,"dns":true,"exit":true,"availableSlots":9})"}) {
    f.health = health;
    assert(!Compose(f, did, epoch, 100, 24).ready);
  }
  for (auto suffix : {R"(,"connectedClients":0})",
                      R"(,"probeRttMs":21,"probeLost":0,"connectedClients":3})"}) {
    f = SampleHost(100);
    f.health.pop_back();
    f.health += suffix;
    auto report = Compose(f, did, epoch, 100, 24);
    assert(report.ready && report.message.contains(suffix));
    assert(!Compose(f, did, epoch, 119, 24).message.contains("connectedClients"));
  }
  for (auto suffix :
       {R"(,"connectedClients":9})", R"(,"connectedClients":-1})",
        R"(,"unknown":1})", R"(,"probeRttMs":3})", R"(,"probeRttMs":501,"probeLost":0})",
        R"(,"probeRttMs":40,"probeLost":3})",
        R"(,"probeRttMs":500,"probeLost":4})"}) {
    f = SampleHost(100);
    f.health.pop_back();
    f.health += suffix;
    assert(!Compose(f, did, epoch, 100, 24).ready);
  }
  for (int clients : {32, 64, 128, 255, 256}) {
    auto expanded = tokenHost;
    for (int i=8; i<32; ++i) expanded.gateway += " roam";
    expanded.health.pop_back();
    expanded.health += R"(,"connectedClients":)" + std::to_string(clients) + "}";
    assert(Compose(expanded,did,epoch,100,24).ready == (clients < 256));
  }
  if (argc == 2) {
    string dir = argv[1], sock = dir + "/run/node.sock";
    auto identity = Identify(sock);
    std::ofstream(dir + "/identity", std::ios::binary)
        .write(reinterpret_cast<const char*>(identity.bundle.data()),
               identity.bundle.size());
    auto now = std::time(nullptr);
    f = SampleHost(now);
    f.observation = std::to_string(now) + " " + std::to_string(now - now % 300 - 300) +
                    " 25 3 8 10 11 12 13 0 0 1 0 64 2 1 1 0 0 0 58 29 1 5 44 0 0 0 0";
    f.observation += " 2430 311 275 290 0 32 0 0 20 20 29 0 0 0 0 0 3 60 8192 0 0 0";
    assert(Compose(f, identity.did, epoch, now, 24).message.contains("hostMetrics"));
    std::ofstream(dir + "/register") << Sign(sock, Compose(f, identity.did, epoch, now, 24));
    f.health.pop_back();
    f.health += R"(,"probeRttMs":21,"probeLost":0,"connectedClients":3})";
    assert(Compose(f, identity.did, epoch, now, 24).ready);
    std::ofstream(dir + "/quality")
        << Sign(sock, Compose(f, identity.did, epoch, now, 24));
    std::this_thread::sleep_until(
        std::chrono::system_clock::from_time_t(now + 1));
    f.health.clear();
    std::ofstream(dir + "/withdraw")
        << Sign(sock, Compose(f, identity.did, epoch, now + 1, 24));
  }
  std::cout << "Registration tests passed\n";
}
