#include "kv_runtime.h"
#include "ownership.h"

#include "threading.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
namespace fortis::storage {
namespace {
KvStore* store = nullptr;
bool runtime_group_commit = false;
KvDurability runtime_durability = KvDurability::RollbackMarker;
char runtime_kv_dir[1024] = "/data";
fortis::base::Mutex runtime_store_mutex;
// Fixed-minute counters are ephemeral. Independent shards grow on demand so
// a small node pays only for the number of subjects it has actually seen.
struct QuotaCounter {
  char key[64];
  uint64_t value;
  uint32_t generation;
  uint32_t hash;
};
constexpr size_t kQuotaShardCount = 32;
constexpr size_t kQuotaInitialSlots = 256;
constexpr size_t kQuotaMaxSlotsPerShard = 8192;
constexpr size_t kQuotaMaxProbes = 64;
struct QuotaShard {
  base::Mutex mutex;
  std::unique_ptr<QuotaCounter[], base::StorageDeleter> entries;
  size_t capacity = 0;
  size_t used = 0;
  int64_t minute = -1;
  uint32_t generation = 0;
};
QuotaShard quota_shards[kQuotaShardCount];

uint32_t quota_hash(const char* key) {
  uint32_t hash = 2166136261u;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(key); *p; ++p) {
    hash ^= *p;
    hash *= 16777619u;
  }
  // Mix the structured prefixes, device IDs and window suffixes before using
  // different bits of the digest for shard selection and open addressing.
  hash ^= hash >> 16;
  hash *= 0x85ebca6bu;
  hash ^= hash >> 13;
  hash *= 0xc2b2ae35u;
  return hash ^ (hash >> 16);
}

QuotaCounter* quota_slot(QuotaCounter* entries, size_t capacity, uint32_t generation,
                         const char* key, uint32_t hash) {
  for (size_t probe = 0; probe < kQuotaMaxProbes; ++probe) {
    auto& entry = entries[(hash + probe) & (capacity - 1)];
    if (entry.generation != generation || (entry.hash == hash && strcmp(entry.key, key) == 0))
      return &entry;
  }
  return nullptr;
}

bool grow_quota_shard(QuotaShard& shard) {
  for (size_t capacity = shard.capacity ? shard.capacity * 2 : kQuotaInitialSlots;
       capacity <= kQuotaMaxSlotsPerShard; capacity *= 2) {
    auto entries = base::AllocateZeroedStorage<QuotaCounter[]>(capacity, sizeof(QuotaCounter));
    if (!entries) return false;
    bool moved = true;
    for (size_t i = 0; i < shard.capacity; ++i) {
      const auto& current = shard.entries[i];
      if (current.generation != shard.generation) continue;
      auto* next = quota_slot(entries.get(), capacity, shard.generation, current.key, current.hash);
      if (!next) {
        moved = false;
        break;
      }
      *next = current;
    }
    if (!moved) continue;
    shard.entries = std::move(entries);
    shard.capacity = capacity;
    return true;
  }
  return false;
}
}
void RuntimeKvSetDirectory(const char* directory, bool group_commit, KvDurability durability) {
  fortis::base::LockGuard lock(runtime_store_mutex);
  if (!lock.locked()) return;
  if (store) return;
  runtime_group_commit = group_commit;
  runtime_durability = durability;
  if (directory && *directory && strlen(directory) < sizeof(runtime_kv_dir))
    snprintf(runtime_kv_dir, sizeof(runtime_kv_dir), "%s", directory);
}
KvStore* RuntimeKvStore() {
  fortis::base::LockGuard lock(runtime_store_mutex);
  if (!lock.locked()) return nullptr;
  if (store) return store;
  auto* candidate = fortis::base::New<KvStore>(runtime_group_commit, false, runtime_durability);
  if (!candidate) return nullptr;
  if (!candidate->Open(runtime_kv_dir)) {
    fortis::base::Delete(candidate); return nullptr;
  }
  store = candidate;
  return store;
}
KvStore* RuntimeKvStoreIfOpen() {
  fortis::base::LockGuard lock(runtime_store_mutex);
  return lock.locked() ? store : nullptr;
}
KvStore* TryRuntimeKvStoreIfOpen() {
  fortis::base::UniqueLock lock(runtime_store_mutex, fortis::base::kTryToLock);
  if (!lock.locked()) return nullptr;
  // The published store pointer is stable for the lifetime of the process.
  KvStore* current = store;
  return current;
}
bool RuntimeKvIncrementWindow(const char* key, int64_t now_ms, int64_t ttl_ms,
                              uint64_t* value) {
  return RuntimeKvIncrementByWindow(key, 1, now_ms, ttl_ms, value);
}
bool RuntimeKvIncrementByWindow(const char* key, int64_t increment, int64_t now_ms,
                                int64_t ttl_ms, uint64_t* value) {
  if (!key || !value || increment <= 0 || now_ms < 0 || ttl_ms <= 0 ||
      ttl_ms > INT64_MAX - now_ms) return false;
  constexpr size_t kKeyCapacity = sizeof(QuotaCounter::key);
  const size_t key_length = strnlen(key, kKeyCapacity);
  if (!key_length || key_length >= kKeyCapacity) return false;
  const uint32_t hash = quota_hash(key);
  auto& shard = quota_shards[(hash >> 16) & (kQuotaShardCount - 1)];
  const int64_t minute = now_ms / 60000;
  base::LockGuard lock(shard.mutex);
  if (!lock.locked()) return false;
  if (minute < shard.minute) {
    // An in-flight request from the previous minute cannot reset current limits.
    *value = UINT64_MAX;
    return true;
  }
  if (minute != shard.minute) {
    shard.minute = minute;
    shard.used = 0;
    if (++shard.generation == 0) {
      for (size_t i = 0; i < shard.capacity; ++i) shard.entries[i].generation = 0;
      shard.generation = 1;
    }
  }
  auto find = [&] {
    return shard.capacity ? quota_slot(shard.entries.get(), shard.capacity, shard.generation, key, hash) : nullptr;
  };
  auto* selected = find();
  const bool existing = selected && selected->generation == shard.generation;
  if (!existing) {
    if (shard.capacity < kQuotaMaxSlotsPerShard &&
        (!selected || shard.used >= shard.capacity * 3 / 4) && grow_quota_shard(shard))
      selected = find();
    // Refuse a new subject if it cannot be tracked. Preserve existing counts
    // on probe exhaustion and on allocation failure.
    if (!selected) {
      *value = UINT64_MAX;
      return true;
    }
    memcpy(selected->key, key, key_length + 1);
    selected->value = 0;
    selected->generation = shard.generation;
    selected->hash = hash;
    ++shard.used;
  }
  if (static_cast<uint64_t>(increment) > UINT64_MAX - selected->value) return false;
  selected->value += static_cast<uint64_t>(increment);
  *value = selected->value;
  return true;
}
}
