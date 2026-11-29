#pragma once

#include "chain_transport.h"

namespace fortis::chains {

bool ParseEthereumQuantity(const Value* value, size_t max_digits, BigInt* out);
bool EthereumAccountAddress(const char* address);
Value* CanonicalEthereumBlockSelector(Arena& arena, Value* hash);
bool EthereumBlockTimestampMs(const Value* block, int64_t* timestamp);
bool RecentEthereumBlock(int64_t timestamp, int64_t now);

// Limit a whole snapshot, including lane wait and provider fallback, to one
// deadline. Each provider attempt has a shorter budget within that deadline.
class EthereumReadTransport final : public ChainTransport {
 public:
  EthereumReadTransport(ChainTransport& transport, uint64_t deadline);
  void Run(Call* calls, size_t count, Arena& arena, uint64_t deadline) override;

 private:
  ChainTransport& transport_;
  uint64_t deadline_;
};

inline constexpr uint32_t kEthereumReadBudgetMs = 10000;

// A public failure code, or null after checking the mainnet chain ID and genesis.
const char* EthereumIdentityFailure(Context& context, const char* url);
Value* EthereumBalanceEvidence(Context& context, const Network& network, const char* address,
                               bool require_proof);

}  // namespace fortis::chains
