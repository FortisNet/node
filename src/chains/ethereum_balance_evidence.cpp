#include "ethereum_balance_evidence.h"

#include <string.h>

namespace fortis::chains {
namespace tj = codec::tj;
namespace {

constexpr size_t kMaxProofNodes = 65;
constexpr size_t kMaxNodeBytes = 1024;
constexpr int64_t kLatestAgeMs = 5 * 60000;
constexpr int64_t kCheckpointAgeMs = 60 * 60000;
constexpr int64_t kFutureSkewMs = 60000;
constexpr char kGenesisHash[] = "0xd4e56740f876aef8c010b86a40d5f56745a118d0906a34e69aec8c0db1cb8fa3";

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool hex_bytes(const char* text, size_t length, uint8_t* out, size_t bytes) {
  if (length != 2 + 2 * bytes || text[0] != '0' || text[1] != 'x') return false;
  for (size_t i = 0; i < bytes; ++i) {
    const int high = hex_digit(text[2 + 2 * i]), low = hex_digit(text[3 + 2 * i]);
    if (high < 0 || low < 0) return false;
    out[i] = static_cast<uint8_t>((high << 4) | low);
  }
  return true;
}

bool quantity(const Value* value, size_t max_digits, BigInt* out) {
  if (!tj::IsString(value) || value->length < 3 || value->length > 2 + max_digits ||
      value->text[0] != '0' || value->text[1] != 'x' ||
      (value->length > 3 && value->text[2] == '0')) return false;
  for (size_t i = 2; i < value->length; ++i)
    if (hex_digit(value->text[i]) < 0) return false;
  return BigInt::ParseHex(value->text + 2, value->length - 2, out);
}

Value* params(Arena& arena, Value* first, Value* second, Value* third = nullptr) {
  Value* array = tj::Arr(arena);
  if (!array || !tj::Push(arena, array, first) || !tj::Push(arena, array, second) ||
      (third && !tj::Push(arena, array, third))) return nullptr;
  return array;
}

Call rpc(Context& context, const char* url, const char* method, const Value* arguments) {
  Call call;
  call.urls = &url;
  call.url_count = 1;
  call.method = method;
  call.params = arguments;
  // Full block replies include transaction hashes even when full transactions
  // are disabled. Keep the transport's response cap for those replies.
  if (strcmp(method, "eth_getProof") == 0) call.max_response_bytes = 144 * 1024;
  context.transport->Run(call, *context.arena);
  call.urls = nullptr;
  return call;
}

struct Rlp {
  const uint8_t* encoded = nullptr;
  const uint8_t* data = nullptr;
  size_t size = 0;
  size_t encoded_size = 0;
  bool list = false;
};

bool read_rlp(const uint8_t* bytes, size_t size, Rlp* item) {
  if (size == 0) return false;
  const uint8_t prefix = bytes[0];
  if (prefix < 0x80) {
    *item = {bytes, bytes, 1, 1, false};
    return true;
  }
  const bool list = prefix >= 0xc0;
  const uint8_t base = list ? 0xc0 : 0x80;
  size_t payload = prefix - base, header = 1;
  if (payload > 55) {
    const size_t width = payload - 55;
    if (width > 2 || size <= width || bytes[1] == 0) return false;
    payload = 0;
    for (size_t i = 1; i <= width; ++i) payload = (payload << 8) | bytes[i];
    if (payload < 56) return false;
    header += width;
  }
  if (payload > size - header || (!list && payload == 1 && bytes[header] < 0x80)) return false;
  *item = {bytes, bytes + header, payload, header + payload, list};
  return true;
}

bool list_items(const Rlp& list, Rlp* items, size_t capacity, size_t* count) {
  if (!list.list) return false;
  *count = 0;
  size_t offset = 0;
  while (offset < list.size) {
    if (*count == capacity || !read_rlp(list.data + offset, list.size - offset, &items[*count])) return false;
    offset += items[(*count)++].encoded_size;
  }
  return true;
}

bool scalar(const Rlp& item, size_t max_bytes) {
  return !item.list && item.size <= max_bytes && (item.size == 0 || item.data[0] != 0);
}

bool account_balance(const Rlp& value, BigInt* balance) {
  Rlp account, fields[4];
  size_t count;
  if (value.list || !read_rlp(value.data, value.size, &account) || account.encoded_size != value.size ||
      !list_items(account, fields, 4, &count) || count != 4 ||
      !scalar(fields[0], 8) || !scalar(fields[1], 32) ||
      fields[2].list || fields[2].size != 32 || fields[3].list || fields[3].size != 32) return false;
  for (size_t i = 0; i < fields[1].size; ++i)
    if (!balance->MulSmall(256) || !balance->AddSmall(fields[1].data[i])) return false;
  return true;
}

uint8_t nibble(const uint8_t* bytes, size_t index) {
  return index % 2 ? bytes[index / 2] & 15 : bytes[index / 2] >> 4;
}

enum class ProofStatus { kInvalid, kAbsent, kPresent };

ProofStatus verify_account(const Value* nodes, const uint8_t root[32], const char* address, BigInt* balance) {
  if (!tj::IsArray(nodes) || nodes->count > kMaxProofNodes) return ProofStatus::kInvalid;
  uint8_t address_bytes[20], key[32], digest[32], expected[32], buffer[kMaxNodeBytes];
  if (!hex_bytes(address, strlen(address), address_bytes, sizeof(address_bytes))) return ProofStatus::kInvalid;
  Keccak256(address_bytes, sizeof(address_bytes), key);
  const uint8_t empty = 0x80;
  Keccak256(&empty, 1, digest);
  if (nodes->count == 0)
    return memcmp(root, digest, 32) == 0 ? ProofStatus::kAbsent : ProofStatus::kInvalid;

  memcpy(expected, root, 32);
  size_t depth = 0, next = 0;
  Rlp embedded;
  for (size_t visited = 0; visited < kMaxProofNodes; ++visited) {
    Rlp node = embedded;
    embedded = {};
    if (!node.encoded) {
      if (next == nodes->count) return ProofStatus::kInvalid;
      const Value* encoded = nodes->items[next++];
      if (!tj::IsString(encoded) || encoded->length < 4 || encoded->length % 2 ||
          encoded->length > 2 + 2 * kMaxNodeBytes) return ProofStatus::kInvalid;
      const size_t size = (encoded->length - 2) / 2;
      if ((next > 1 && size < 32) || !hex_bytes(encoded->text, encoded->length, buffer, size) ||
          !read_rlp(buffer, size, &node) || node.encoded_size != size) return ProofStatus::kInvalid;
      Keccak256(buffer, size, digest);
      if (memcmp(digest, expected, 32) != 0) return ProofStatus::kInvalid;
    }
    Rlp fields[17];
    size_t count;
    if (!list_items(node, fields, 17, &count)) return ProofStatus::kInvalid;
    const auto absent = next == nodes->count ? ProofStatus::kAbsent : ProofStatus::kInvalid;
    const Rlp* child;
    if (count == 17) {
      if (depth == 64 || fields[16].list || fields[16].size) return ProofStatus::kInvalid;
      child = &fields[nibble(key, depth++)];
      if (!child->list && child->size == 0) return absent;
    } else if (count == 2 && !fields[0].list && fields[0].size) {
      const uint8_t flags = fields[0].data[0] >> 4;
      if (flags > 3 || (!(flags & 1) && nibble(fields[0].data, 1))) return ProofStatus::kInvalid;
      const size_t start = flags & 1 ? 1 : 2;
      const size_t length = 2 * fields[0].size - start;
      const bool leaf = (flags & 2) != 0;
      if (length > 64 - depth || (leaf ? length != 64 - depth : length == 0 || length == 64 - depth))
        return ProofStatus::kInvalid;
      for (size_t i = 0; i < length; ++i)
        if (nibble(fields[0].data, start + i) != nibble(key, depth + i)) return absent;
      depth += length;
      if (leaf) return next == nodes->count && account_balance(fields[1], balance)
          ? ProofStatus::kPresent : ProofStatus::kInvalid;
      child = &fields[1];
    } else {
      return ProofStatus::kInvalid;
    }
    if (child->list && child->encoded_size < 32) embedded = *child;
    else if (!child->list && child->size == 32) memcpy(expected, child->data, 32);
    else return ProofStatus::kInvalid;
  }
  return ProofStatus::kInvalid;
}

Value* unavailable(Arena& arena, const char* reason) {
  Value* out = tj::Obj(arena);
  return out && tj::Set(arena, out, "status", tj::Str(arena, "unavailable")) &&
      tj::Set(arena, out, "reason", tj::Str(arena, reason)) ? out : nullptr;
}

const char* failure_reason(const Call& call) {
  if (call.http_status == 429 || call.failure == CallFailure::kLaneBusy) return "provider_throttled";
  if (call.has_code && (call.code == -32601 || call.code == -32004)) return "operation_unsupported";
  return "provider_unavailable";
}

Value* evidence(Arena& arena, const char* source, const char* group, const char* address,
                Value* header, const BigInt& balance, int64_t now, int64_t timestamp,
                Value* proof, ProofStatus status) {
  Value* out = tj::Obj(arena);
  Value* block = tj::Obj(arena);
  if (!out || !block ||
      !tj::Set(arena, out, "status", tj::Str(arena, "available")) ||
      !tj::Set(arena, out, "verification", tj::Str(arena, proof ? "proof-verified" : "provider-reported")) ||
      !tj::Set(arena, out, "address", tj::Str(arena, address)) ||
      !tj::Set(arena, out, "balanceRaw", balance.ToValue(arena)) ||
      !tj::Set(arena, out, "source", tj::Str(arena, source)) ||
      !tj::Set(arena, out, "operatorGroup", group ? tj::Str(arena, group) : tj::Null(arena)) ||
      !tj::Set(arena, out, "observedAtMs", tj::Num(arena, static_cast<double>(now))) ||
      !tj::Set(arena, out, "cache", tj::Str(arena, "uncached")) ||
      !tj::Set(arena, block, "chainId", tj::Num(arena, 1)) ||
      !tj::Set(arena, block, "height", tj::Get(header, "number")) ||
      !tj::Set(arena, block, "hash", tj::Get(header, "hash")) ||
      !tj::Set(arena, block, "timestampMs", tj::Num(arena, static_cast<double>(timestamp))) ||
      !tj::Set(arena, block, "finality", tj::Str(arena, proof ? "finalized" : "latest")) ||
      !tj::Set(arena, out, "block", block)) return nullptr;
  if (proof && (!tj::Set(arena, block, "stateRoot", tj::Get(header, "stateRoot")) ||
                !tj::Set(arena, out, "trustAnchor", tj::Str(arena, "operator-finalized-checkpoint")) ||
                !tj::Set(arena, out, "accountExists", tj::Bool(arena, status == ProofStatus::kPresent)) ||
                !tj::Set(arena, out, "accountProof", proof))) return nullptr;
  return out;
}

}  // namespace

bool ParseEthereumQuantity(const Value* value, size_t max_digits, BigInt* out) {
  return quantity(value, max_digits, out);
}

bool EthereumAccountAddress(const char* address) {
  uint8_t bytes[20];
  return hex_bytes(address, strlen(address), bytes, sizeof(bytes));
}

Value* CanonicalEthereumBlockSelector(Arena& arena, Value* hash) {
  uint8_t bytes[32];
  if (!tj::IsString(hash) || !hex_bytes(hash->text, hash->length, bytes, sizeof(bytes))) return nullptr;
  Value* selector = tj::Obj(arena);
  return selector && tj::Set(arena, selector, "blockHash", hash) &&
      tj::Set(arena, selector, "requireCanonical", tj::Bool(arena, true)) ? selector : nullptr;
}

bool EthereumBlockTimestampMs(const Value* block, int64_t* timestamp) {
  BigInt seconds;
  if (!quantity(tj::Get(block, "timestamp"), 12, &seconds)) return false;
  *timestamp = static_cast<int64_t>(seconds.LowU64()) * 1000;
  return true;
}

bool RecentEthereumBlock(int64_t timestamp, int64_t now) {
  return timestamp <= now + kFutureSkewMs && now - timestamp <= kLatestAgeMs;
}

EthereumReadTransport::EthereumReadTransport(ChainTransport& transport, uint64_t deadline)
    : transport_(transport), deadline_(deadline) {
  const uint64_t attempt_deadline = ChainMonotonicMs() + 3200;
  if (attempt_deadline < deadline_) deadline_ = attempt_deadline;
}

void EthereumReadTransport::Run(Call* calls, size_t count, Arena& arena, uint64_t deadline) {
  for (size_t i = 0; i < count; ++i)
    if (!calls[i].timeout_ms || calls[i].timeout_ms > 1600) calls[i].timeout_ms = 1600;
  transport_.Run(calls, count, arena, deadline < deadline_ ? deadline : deadline_);
}

const char* EthereumIdentityFailure(Context& context, const char* url) {
  const Call chain = rpc(context, url, "eth_chainId", nullptr);
  if (!chain.ok()) return failure_reason(chain);
  BigInt id;
  if (!quantity(chain.value, 16, &id)) return "malformed_provider_response";
  if (id.LowU64() != 1) return "wrong_chain";
  Arena& arena = *context.arena;
  Value* arguments = params(arena, tj::Str(arena, "0x0"), tj::Bool(arena, false));
  if (!arguments) return "provider_unavailable";
  const Call genesis = rpc(context, url, "eth_getBlockByNumber", arguments);
  if (!genesis.ok()) return failure_reason(genesis);
  const Value* hash = tj::Get(genesis.value, "hash");
  if (!tj::IsString(hash) || !tj::StringEquals(tj::Get(genesis.value, "number"), "0x0"))
    return "malformed_provider_response";
  return tj::StringEquals(hash, kGenesisHash) ? nullptr : "wrong_chain";
}

Value* EthereumBalanceEvidence(Context& context, const Network& network, const char* address, bool require_proof) {
  Arena& arena = *context.arena;
  const auto& config = *context.config;
  const auto& anchor = config.ethereum_checkpoint;
  const int64_t started = context.Now();
  if (require_proof && !anchor.timestamp_ms) return unavailable(arena, "checkpoint_unconfigured");
  if (require_proof && (anchor.timestamp_ms > started || started - anchor.timestamp_ms > kCheckpointAgeMs))
    return unavailable(arena, "checkpoint_stale");

  const size_t count = config.ethereum_rpc_count ? config.ethereum_rpc_count : network.rpc_url_count;
  const uint64_t deadline = ChainMonotonicMs() + kEthereumReadBudgetMs;
  const char* reason = require_proof ? "proof_unavailable" : "provider_unavailable";
  bool verification_failed = false;
  for (size_t i = 0; i < count && ChainMonotonicMs() < deadline; ++i) {
    const auto* provider = config.ethereum_rpc_count ? &config.ethereum_rpcs[i] : nullptr;
    if (require_proof && (!provider || !provider->proofs)) continue;
    const char* url = provider ? provider->url : network.rpc_urls[i];
    const auto mark = tj::MarkOf(arena);
    EthereumReadTransport bounded(*context.transport, deadline);
    Context selected = context;
    selected.transport = &bounded;
    if (const char* identity_failure = EthereumIdentityFailure(selected, url)) {
      reason = identity_failure;
      tj::Rewind(arena, mark);
      continue;
    }

    Value* arguments = params(arena, tj::Str(arena, require_proof ? anchor.height : "latest"), tj::Bool(arena, false));
    if (!arguments) return nullptr;
    const Call header = rpc(selected, url, "eth_getBlockByNumber", arguments);
    Value* height = tj::Get(header.value, "number");
    Value* hash = tj::Get(header.value, "hash");
    BigInt number;
    int64_t timestamp = 0;
    uint8_t hash_bytes[32], root[32];
    if (!header.ok()) reason = failure_reason(header);
    else if (!quantity(height, 16, &number) || !tj::IsString(hash) ||
        !hex_bytes(hash->text, hash->length, hash_bytes, sizeof(hash_bytes)) ||
        !EthereumBlockTimestampMs(header.value, &timestamp)) reason = "malformed_provider_response";
    else {
      BigInt balance;
      Value* proof = nullptr;
      ProofStatus status = ProofStatus::kInvalid;
      bool available = false;
      if (require_proof) {
        const Value* state_root = tj::Get(header.value, "stateRoot");
        if (!tj::StringEquals(height, anchor.height) || !tj::StringEquals(hash, anchor.hash) ||
            !tj::StringEquals(state_root, anchor.state_root) || timestamp != anchor.timestamp_ms) {
          verification_failed = true;
        } else {
          arguments = params(arena, tj::Str(arena, address), tj::Arr(arena), height);
          if (!arguments) return nullptr;
          const Call read = rpc(selected, url, "eth_getProof", arguments);
          proof = tj::Get(read.value, "accountProof");
          if (!read.ok()) reason = failure_reason(read);
          else if (!proof || proof->type == tj::Type::kNull) reason = "proof_unavailable";
          else {
            if (!hex_bytes(anchor.state_root, 66, root, sizeof(root))) return nullptr;
            status = verify_account(proof, root, address, &balance);
            available = status != ProofStatus::kInvalid;
            verification_failed |= !available;
          }
        }
      } else if (!RecentEthereumBlock(timestamp, started)) {
        reason = "stale_block";
      } else {
        Value* selector = CanonicalEthereumBlockSelector(arena, hash);
        if (!selector) return nullptr;
        arguments = params(arena, tj::Str(arena, address), selector);
        if (!arguments) return nullptr;
        const Call read = rpc(selected, url, "eth_getBalance", arguments);
        available = read.ok() && quantity(read.value, 64, &balance);
        if (!available) reason = read.ok() ? "malformed_provider_response" : failure_reason(read);
      }
      if (available) {
        char host[300];
        if (!provider && !UrlHost(url, host, sizeof(host))) return nullptr;
        return evidence(arena, provider ? provider->source : host, provider ? provider->group : nullptr,
                        address, header.value, balance, context.Now(), timestamp, proof, status);
      }
    }
    tj::Rewind(arena, mark);
  }
  return unavailable(arena, verification_failed ? "verification_failed" : reason);
}

}  // namespace fortis::chains
