#include "chain_family_drivers.h"
#include "fake_seams.h"
#include "scripted_chain_transport.h"
#include "test_support.h"
#include "unit_test_support.h"

#include <string>

namespace {
using namespace fortis::chains;
using fortis::testing::ChainExchange;
using fortis::testing::ScriptedChainTransport;
namespace tj = fortis::codec::tj;

constexpr char kAddress[] = "0x1111111111111111111111111111111111111111";
constexpr char kToken[] = "erc20:0x2222222222222222222222222222222222222222";
constexpr char kEndpoint[] = "https://node.invalid";
constexpr char kBalanceAtTip[] = R"(["0x1111111111111111111111111111111111111111","0x10"])";
constexpr char kBalanceAtParent[] = R"(["0x1111111111111111111111111111111111111111","0xf"])";
constexpr char kParentBalance[] = R"("0x123")";

struct Fixture {
  fortis::testing::JsonArena arena;
  Network network{};
  fortis::config::ProviderRuntimeConfig config{};
  fortis::testing::ManualClock clock{1700000000000};
  Context context{nullptr, &arena.get(), &config, &clock};
  Error error{};
  Value* result = nullptr;

  Fixture() {
    std::snprintf(network.id, sizeof(network.id), "eth-mainnet");
    network.rpc_urls[0] = kEndpoint;
    network.rpc_url_count = 1;
  }

  bool Balance(ScriptedChainTransport& script, const char* const* tokens = nullptr, size_t count = 0) {
    context.transport = &script;
    const bool ok = kEvmDriver.Balances(context, network, kAddress, tokens, count, &result, &error);
    assert(script.Finished());
    return ok;
  }
};

void parent_retry_keeps_one_snapshot() {
  Fixture f;
  ScriptedChainTransport script{
    {{"eth_blockNumber", R"("0x10")", "[]", kEndpoint}},
    {{.target = "eth_getBalance", .params = kBalanceAtTip, .failure = CallFailure::kAnswer,
      .message = "Requested height 16 not yet available"}},
    {{"eth_getBalance", kParentBalance, kBalanceAtParent, kEndpoint}},
  };
  assert(f.Balance(script) && f.error.ok());
  assert(tj::StringEquals(tj::Get(tj::Get(f.result, "native"), "balanceRaw"), "291"));
  assert(tj::StringEquals(tj::Get(tj::Get(f.result, "reference"), "value"), "15"));
  assert(tj::Get(tj::Get(f.result, "native"), "decimals")->number == 18);
  assert(tj::StringEquals(tj::Get(tj::Get(f.result, "native"), "source"), "rpc:node.invalid"));
}

void reject_bad_snapshots() {
  {
    Fixture f;
    ScriptedChainTransport script{{{"eth_blockNumber", R"({"bad":"shape"})", "[]"}}};
    assert(!f.Balance(script) && f.error.kind == ErrorKind::kUpstream);
    assert(std::string_view(f.error.message) == "eth_blockNumber: not a quantity");
  }
  {
    Fixture f;
    ScriptedChainTransport script{
      {{"eth_blockNumber", R"("0x10")", "[]"}},
      {{.target = "eth_getBalance", .params = kBalanceAtTip, .failure = CallFailure::kTransport,
        .message = "safe latest"}},
    };
    assert(!f.Balance(script) && f.error.kind == ErrorKind::kUpstream);
  }
  {
    Fixture f;
    ScriptedChainTransport script{
      {{"eth_blockNumber", R"("0x10")", "[]"}},
      {{"eth_getBalance", "null", kBalanceAtTip}},
    };
    assert(!f.Balance(script) && std::string_view(f.error.message) == "eth_getBalance: not a quantity");
  }
  {
    Fixture f;
    ScriptedChainTransport script{};
    f.network.rpc_url_count = 0;
    assert(!f.Balance(script) && f.error.kind == ErrorKind::kRange);
  }
}

void failed_multicall_decoding_falls_back_at_pinned_height() {
  Fixture f;
  const char* tokens[] = {"bad-asset", kToken, "erc20:0xinvalid",
                          "erc20:0x3333333333333333333333333333333333333333"};
  ScriptedChainTransport script{
    {{"eth_blockNumber", R"("0x10")"}},
    {{"eth_getBalance", R"("0x8")", kBalanceAtTip}},
    {{"eth_call", R"("0x")"}},
    {{"eth_call", R"("0x0000000000000000000000000000000000000000000000000000000000000014")",
      R"([{"to":"0x2222222222222222222222222222222222222222","data":"0x70a082310000000000000000000000001111111111111111111111111111111111111111"},"0x10"])"}},
    {{.target = "eth_call", .failure = CallFailure::kAnswer, .message = "execution reverted"}},
  };
  assert(f.Balance(script, tokens, std::size(tokens)));
  const auto* rows = tj::Get(f.result, "tokens");
  assert(rows && rows->count == 1);
  const auto* entry = rows->items[0];
  assert(tj::StringEquals(tj::Get(entry, "tokenId"), kToken));
  assert(tj::StringEquals(tj::Get(entry, "balanceRaw"), "20"));
  assert(tj::Get(entry, "decimals")->number == 18);
  assert(tj::Get(entry, "symbol")->type == tj::Type::kNull);
}

void profile_skips_wrong_chain_and_uses_hash_selector() {
  Fixture f;
  constexpr char kWrong[] = "https://wrong-chain.invalid";
  constexpr char kHash[] = "0xaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  f.config.ethereum_rpc_count = 2;
  std::snprintf(f.config.ethereum_rpcs[0].url, sizeof(f.config.ethereum_rpcs[0].url), "%s", kWrong);
  std::snprintf(f.config.ethereum_rpcs[1].url, sizeof(f.config.ethereum_rpcs[1].url), "%s", kEndpoint);
  std::snprintf(f.config.ethereum_rpcs[1].source, sizeof(f.config.ethereum_rpcs[1].source), "fixture-rpc");
  const std::string head = std::string(R"({"number":"0x10","timestamp":"0x6553f100","hash":")") + kHash + R"("})";
  const std::string params = std::string(R"(["0x1111111111111111111111111111111111111111",{"blockHash":")") +
      kHash + R"(","requireCanonical":true}])";
  ScriptedChainTransport script{
    {{"eth_chainId", R"("0x38")", "[]", kWrong}},
    {{"eth_chainId", R"("0x1")", "[]", kEndpoint}},
    {{"eth_getBlockByNumber", R"({"number":"0x0","hash":"0xd4e56740f876aef8c010b86a40d5f56745a118d0906a34e69aec8c0db1cb8fa3"})",
      R"(["0x0",false])", kEndpoint}},
    {{"eth_getBlockByNumber", head.c_str(), R"(["latest",false])", kEndpoint}},
    {{"eth_getBalance", R"("0xa")", params.c_str(), kEndpoint}},
  };
  assert(f.Balance(script) && f.error.ok());
  assert(tj::StringEquals(tj::Get(tj::Get(f.result, "native"), "source"), "fixture-rpc"));
}

void insight_uses_the_first_completed_failure() {
  Fixture f;
  ScriptedChainTransport healthy{{
    {"eth_getCode", R"("0x0")", R"(["0x1111111111111111111111111111111111111111","latest"])"},
    {"eth_getTransactionCount", R"("0x3")"},
  }};
  f.context.transport = &healthy;
  assert(kEvmDriver.Insight(f.context, f.network, kAddress, &f.result, &f.error) && healthy.Finished());
  assert(tj::StringEquals(tj::Get(f.result, "kind"), "eoa"));
  assert(tj::Get(f.result, "exists")->type == tj::Type::kTrue);
  assert(tj::Get(f.result, "txCount")->number == 3);

  ScriptedChainTransport failed{{
    {.target = "eth_getCode", .failure = CallFailure::kTransport, .settled_rank = 2},
    {.target = "eth_getTransactionCount", .failure = CallFailure::kLaneBusy, .settled_rank = 1,
     .retry_after_ms = 430},
  }};
  f.context.transport = &failed;
  assert(!kEvmDriver.Insight(f.context, f.network, kAddress, &f.result, &f.error) && failed.Finished());
  assert(f.error.kind == ErrorKind::kLaneBusy && f.error.retry_after_ms == 430);
}

void transaction_status_loads_receipts_only_for_mined_transactions() {
  struct Case { const char* transaction; const char* receipt; const char* status; };
  for (const auto& test : {Case{R"({"blockNumber":"0x10"})", R"({"status":"0x0","gasUsed":"0x95"})", "failed"},
                           Case{R"({"blockNumber":"0x10"})", R"({"status":"0x1"})", "confirmed"},
                           Case{R"({"blockNumber":"0x10"})", "null", "pending"}}) {
    Fixture f;
    ScriptedChainTransport script{
      {{"eth_getTransactionByHash", test.transaction, R"(["0xbeef"])"}},
      {{"eth_getTransactionReceipt", test.receipt, R"(["0xbeef"])"},
       {"eth_blockNumber", R"("0x12")", "[]"}},
    };
    f.context.transport = &script;
    assert(kEvmDriver.TxStatus(f.context, f.network, "0xbeef", &f.result, &f.error) && script.Finished());
    assert(tj::StringEquals(tj::Get(f.result, "status"), test.status));
    assert(tj::Get(tj::Get(f.result, "detail"), "confirmations")->number == 3);
  }
  Fixture f;
  ScriptedChainTransport pending{{{"eth_getTransactionByHash", R"({"blockNumber":null})"}}};
  f.context.transport = &pending;
  assert(kEvmDriver.TxStatus(f.context, f.network, "0xbeef", &f.result, &f.error) && pending.Finished());
  assert(tj::StringEquals(tj::Get(f.result, "status"), "pending"));
}

void transaction_status_distinguishes_missing_and_provider_failure() {
  Fixture f;
  ScriptedChainTransport missing{{{"eth_getTransactionByHash", "null", R"(["0xbeef"])"}}};
  f.context.transport = &missing;
  assert(kEvmDriver.TxStatus(f.context, f.network, "0xbeef", &f.result, &f.error) && missing.Finished());
  assert(f.result == nullptr && f.error.ok());

  ScriptedChainTransport refused{
    {{"eth_getTransactionByHash", R"({"blockNumber":"0x10"})", R"(["0xbeef"])"}},
    {{.target = "eth_getTransactionReceipt", .failure = CallFailure::kTransport, .message = "receipt unavailable",
      .settled_rank = 2},
     {.target = "eth_blockNumber", .failure = CallFailure::kLaneBusy, .settled_rank = 1, .retry_after_ms = 1700}},
  };
  f.context.transport = &refused;
  assert(!kEvmDriver.TxStatus(f.context, f.network, "0xbeef", &f.result, &f.error) && refused.Finished());
  assert(f.result == nullptr && f.error.kind == ErrorKind::kLaneBusy && f.error.retry_after_ms == 1700);

  ScriptedChainTransport unavailable{{{.target = "eth_getTransactionByHash", .failure = CallFailure::kTransport,
                                       .message = "provider unavailable"}}};
  f.context.transport = &unavailable;
  assert(!kEvmDriver.TxStatus(f.context, f.network, "0xbeef", &f.result, &f.error) && unavailable.Finished());
  assert(f.error.kind == ErrorKind::kUpstream && f.result == nullptr);
}

void nft_read_normalizes_metadata_and_rejects_a_bad_shape() {
  Fixture f;
  f.config.alchemy_api_key_configured = true;
  std::snprintf(f.config.alchemy_api_key, sizeof(f.config.alchemy_api_key), "fixture");
  const ChainExchange response{
      .target = "/nft/v3/fixture/getNFTsForOwner?owner=0x1111111111111111111111111111111111111111",
      .result = R"({"ownedNfts":[{"tokenId":"1","contract":{"address":"0xAA","name":"Collection","isSpam":true},"tokenType":"ERC721","image":{"cachedUrl":"image"}},{"tokenId":2}]})",
      .endpoint = "https://eth-mainnet.g.alchemy.com", .kind = CallKind::kGet};
  ScriptedChainTransport healthy{{response}};
  f.context.transport = &healthy;
  assert(kEvmDriver.ReadNfts(f.context, f.network, kAddress, &f.result, &f.error) && healthy.Finished());
  assert(f.result->count == 1);
  const auto* item = f.result->items[0];
  assert(tj::StringEquals(tj::Get(item, "nftId"), "eth-mainnet:0xaa:1"));
  assert(tj::StringEquals(tj::Get(item, "standard"), "erc721"));
  assert(tj::Get(tj::Get(item, "flags"), "spam")->type == tj::Type::kTrue);

  auto bad = response;
  bad.result = R"({"ownedNfts":[null]})";
  ScriptedChainTransport malformed{{bad}};
  f.context.transport = &malformed;
  assert(!kEvmDriver.ReadNfts(f.context, f.network, kAddress, &f.result, &f.error) && malformed.Finished());
  assert(std::string_view(f.error.message) == "ownedNfts entry is null");
}

void etherscan_full_page_advances_one_cursor() {
  Fixture f;
  f.network.has_evm_chain_id = true;
  f.network.evm_chain_id = 1;
  f.config.etherscan_api_key_configured = true;
  std::snprintf(f.config.etherscan_api_key, sizeof(f.config.etherscan_api_key), "fixture");
  ScriptedChainTransport script{{
    {.target = "?chainid=1&module=account&action=txlist",
     .result = R"({"status":"1","result":[{"hash":"0xbeef","from":"0x2222222222222222222222222222222222222222","to":"0x1111111111111111111111111111111111111111","value":"9007199254740993","blockNumber":"100","timeStamp":"1700000000","isError":"0"}]})",
     .endpoint = "https://api.etherscan.io/v2/api", .kind = CallKind::kGet},
    {.target = "?chainid=1&module=account&action=tokentx",
     .result = R"({"status":"0","message":"No transactions found","result":[]})", .kind = CallKind::kGet},
  }};
  f.context.transport = &script;
  SourceResult out;
  assert(kEvmSource.Fetch(f.context, f.network, kAddress, nullptr, 1, &out, &f.error) && script.Finished());
  assert(!out.unavailable && !out.backfill_complete && out.records->count == 1);
  const auto* row = out.records->items[0];
  assert(tj::StringEquals(tj::Get(row, "direction"), "incoming"));
  assert(tj::StringEquals(tj::Get(row, "amountRaw"), "9007199254740993"));
  const auto* state = tj::Get(tj::Get(tj::Get(out.state, "sources"), "etherscan"), "native");
  assert(tj::Get(state, "page")->number == 2);
}
}  // namespace

int main() try {
  fortis::testing::UnitSuite suite;
  suite.Run("tip race retries one parent snapshot", parent_retry_keeps_one_snapshot);
  suite.Run("malformed and unavailable balance snapshots", reject_bad_snapshots);
  suite.Run("multicall fallback keeps pin and omits unavailable tokens", failed_multicall_decoding_falls_back_at_pinned_height);
  suite.Run("profile rejects one wrong chain and pins the next", profile_skips_wrong_chain_and_uses_hash_selector);
  suite.Run("insight selects the first settled error", insight_uses_the_first_completed_failure);
  suite.Run("pending, confirmed and reverted transaction paths", transaction_status_loads_receipts_only_for_mined_transactions);
  suite.Run("transaction absence and provider error classification", transaction_status_distinguishes_missing_and_provider_failure);
  suite.Run("NFT normalization and malformed payload", nft_read_normalizes_metadata_and_rejects_a_bad_shape);
  suite.Run("Etherscan transfers and first page cursor", etherscan_full_page_advances_one_cursor);
  return suite.Finish("chain_evm_test");
} catch (...) {
  return fortis::test::ReportException();
}
