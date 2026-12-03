#pragma once

#include "chain_transport.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fortis::testing {

// An ordered script of transport runs. A run can contain parallel requests
// and explicitly model their settlement order.
struct ChainExchange {
  const char* target;
  const char* result = "null";
  const char* params = nullptr;
  const char* endpoint = nullptr;
  chains::CallKind kind = chains::CallKind::kJsonRpc;
  chains::CallFailure failure = chains::CallFailure::kNone;
  const char* message = "";
  uint32_t settled_rank = 0;
  uint32_t retry_after_ms = 0;
};

class ScriptedChainTransport final : public chains::ChainTransport {
 public:
  explicit ScriptedChainTransport(std::initializer_list<std::initializer_list<ChainExchange>> runs) {
    for (const auto& run : runs) runs_.emplace_back(run);
  }

  void Run(chains::Call* calls, size_t count, chains::Arena& arena, uint64_t) override {
    if (next_ == runs_.size()) throw std::runtime_error("unexpected transport run");
    const auto& run = runs_[next_++];
    if (run.size() != count) throw std::runtime_error("wrong request count in transport run");
    for (size_t i = 0; i < count; ++i) {
      auto& call = calls[i];
      const auto& expected = run[i];
      const char* target = call.kind == chains::CallKind::kJsonRpc ? call.method : call.path;
      if (call.kind != expected.kind || !target || !std::string_view(target).starts_with(expected.target) ||
          (call.kind == chains::CallKind::kJsonRpc && std::strcmp(target, expected.target) != 0))
        throw std::runtime_error(std::string("expected transport target ") + expected.target +
                                 ", got " + (target ? target : "<none>"));
      if (expected.endpoint && (!call.url_count || std::strcmp(call.urls[0], expected.endpoint) != 0))
        throw std::runtime_error(std::string("wrong endpoint for ") + target);
      if (expected.params && Json(call.params) != expected.params)
        throw std::runtime_error(std::string("wrong params for ") + target + ": " + Json(call.params));
      call.failure = expected.failure;
      call.settled_rank = expected.settled_rank ? expected.settled_rank : static_cast<uint32_t>(i + 1);
      call.retry_after_ms = expected.retry_after_ms;
      std::snprintf(call.message, sizeof(call.message), "%s", expected.message);
      if (!call.ok()) continue;
      call.http_status = 200;
      call.value = Parse(arena, expected.result);
    }
  }

  bool Finished() const { return next_ == runs_.size(); }

  static chains::Value* Parse(chains::Arena& arena, std::string_view json) {
    auto* value = codec::tj::Parse(arena, reinterpret_cast<const uint8_t*>(json.data()), json.size());
    if (!value) throw std::runtime_error("invalid scripted response");
    return value;
  }

 private:
  static std::string Json(const chains::Value* params) {
    if (!params) return "[]";
    uint8_t bytes[8192];
    codec::tj::OutBuffer out{bytes, sizeof(bytes), 0, true};
    if (!codec::tj::Stringify(params, out)) throw std::runtime_error("could not encode fixture params");
    return {reinterpret_cast<const char*>(bytes), out.used};
  }

  std::vector<std::vector<ChainExchange>> runs_;
  size_t next_ = 0;
};

}  // namespace fortis::testing
