#include "peer_catalog.h"

#include "clock.h"
#include "kv_store.h"
#include "token_json.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fortis::app {
namespace {
namespace tj = codec::tj;

bool ExportRecord(const void* bytes, size_t size) {
  auto arena = tj::GrowingArena(4 * 1024 * 1024);
  const std::unique_ptr<tj::Arena, tj::ArenaBlocksDeleter> blocks(&arena);
  const auto* facts = tj::Parse(arena, static_cast<const uint8_t*>(bytes), size);
  if (!tj::IsObject(facts)) return false;
  const auto* profile = tj::Get(facts, "profile");
  if (!tj::IsObject(profile)) return true;
  const auto* source = tj::Get(facts, "profileSource");
  const auto* observed = tj::Get(facts, "profileAsOf");
  if (!tj::IsString(source) || !tj::IsFinite(observed) || observed->number <= 0) return true;
  const auto* chain = tj::Get(facts, "network");
  const auto* token = tj::Get(facts, "tokenId");
  const auto* name = tj::Get(profile, "name");
  const auto* symbol = tj::Get(profile, "symbol");
  if (!tj::IsString(chain) || !tj::IsString(token) || !tj::IsString(name) || !tj::IsString(symbol)) return true;

  auto* row = tj::Obj(arena);
  if (!row || !tj::Set(arena, row, "chain", tj::Clone(arena, chain)) ||
      !tj::Set(arena, row, "token_id", tj::Clone(arena, token)) ||
      !tj::Set(arena, row, "name", tj::Clone(arena, name)) ||
      !tj::Set(arena, row, "symbol", tj::Clone(arena, symbol)) ||
      !tj::Set(arena, row, "source", tj::Clone(arena, source)) ||
      !tj::Set(arena, row, "observed_at_ms", tj::Clone(arena, observed)))
    return false;
  std::array<uint8_t, 16 * 1024> json;
  tj::OutBuffer out{json.data(), json.size()};
  return tj::Stringify(row, out) && out.ok && fwrite(json.data(), 1, out.used, stdout) == out.used &&
         putchar('\n') != EOF;
}
}  // namespace

int ExportPeerCatalog(const char* directory) {
  const char* durability = std::getenv("FORTIS_KV_DURABILITY");
  if (durability && *durability && strcmp(durability, "commit-slots") != 0 &&
      strcmp(durability, "rollback-marker") != 0)
    return 2;
  const auto mode = durability && strcmp(durability, "commit-slots") == 0 ? storage::KvDurability::CommitSlots
                                                                          : storage::KvDurability::RollbackMarker;
  storage::KvStore store(false, false, mode);
  if (!store.Open(directory)) {
    fputs("Could not exclusively open the disposable database copy\n", stderr);
    return 1;
  }
  storage::KvPageResult page;
  const auto now = base::SystemClock().NowMs();
  do {
    bool valid = true;
    if (!store.Page(
            "token/facts/", page.next_cursor, 64, now, false,
            [&](const char*, const void* bytes, size_t size) {
              valid = ExportRecord(bytes, size);
              return valid;
            },
            &page) ||
        !valid) {
      fputs("Could not export the public token catalog\n", stderr);
      return 1;
    }
  } while (!page.done);
  return fflush(stdout) == 0 ? 0 : 1;
}
}  // namespace fortis::app
