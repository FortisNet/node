# Caching from HTTPS ingress to the provider

Node OS can temporarily replay one public HTTPS response during
maintenance. The running node has its own data caches so it can reuse
quotes and other service data while processing live requests. A cache
hit at each layer means something different. A client can receive a new
HTTP response assembled from existing data even when the HTTP response
itself carries `Cache-Control: no-store`.

- [Request walkthrough](#follow-a-request)
- [Memory ownership and limits](#where-the-data-lives-and-what-limits-memory)
- [Price lookup and fallback](#follow-a-spot-price-through-its-lifetimes)
- [Other live data flows](#read-other-live-cache-results)
- [Background cleanup](#what-the-node-cleans-in-the-background)
- [Risks and diagnostics](#diagnose-freshness-and-memory)
- [Verification](#verify-the-behavior)

## Follow a request

```mermaid
flowchart TD
    Client[Wallet or browser] --> Port[Public HTTPS socket held by Node OS]
    Port --> Owner{Who is accepting connections?}
    Owner -->|Running node| Node[Node handles HTTPS and routes the request]
    Owner -->|Maintenance responder| Match{Eligible public GET with a fresh copy?}
    Match -->|Yes| Hit[200 with Age and X-Fortis-Cache HIT]
    Match -->|No| Retry[503 with Retry-After]
    Node -->|Protected price request| Access[Check access and request limits]
    Access -->|Allowed| Quotes[Look up quotes by currency and canonical asset ID]
    Quotes -->|Reusable data| Answer[Build the response for this client]
    Quotes -->|Needs refresh| Provider[Bounded shared provider work]
    Provider --> Answer
```

1. **The client connects.** Node OS owns the public listening socket.
   In normal operation the node accepts connections from that socket
   and terminates HTTPS itself. It sees the original client address and
   applies its API routing and access rules.
2. **During handover or rollback**, Node OS can temporarily accept HTTPS
   through a maintenance responder. The one eligible request is anonymous
   `GET /node-features.json` on the same configured HTTPS authority,
   with the exact path, no query, and compatible headers. The host must
   have a response whose latest verified capture is still within its
   freshness deadline. Authorization, cookies, range and conditional
   requests, and headers such as `Cache-Control: no-cache` bypass the
   cache. AI conversations and other protected routes always need the
   live node.
3. **If that responder is active**, a fresh match returns `200` with
   `X-Fortis-Cache: HIT` and `Age`. A miss or bypass returns
   `503 Service Unavailable` with `Retry-After: 1`. If there was no
   fresh copy to start the responder, the socket just follows the usual
   handover to the next worker. The next ready node takes over HTTPS.
4. **On a live price request**, the node authorizes the device and applies
   limits before reusing prices. It validates the inputs, looks up each
   quote by its canonical asset ID and fiat currency, and builds a response
   for that request. Two requests with different lists can reuse the same
   quote when both include that asset in the same currency. The price
   response uses `Cache-Control: no-store` even when its values came from
   the node's quote cache.

The host's HTTP cache-control rules govern replay of a whole response.
Inside the node, each service applies its own freshness policy to the
data it uses. For example, the spot-price route can return fresh values
without calling a provider, return stale values with a stale flag while
a shared refresh runs, or arrange a bounded provider lookup when values
are missing or expired. Missing data stays explicit.

## Where the data lives and what limits memory

| Layer | What it keeps | What limits growth |
| --- | --- | --- |
| Node OS maintenance cache | A copy of one public JSON response in memory. A verified anonymous request to the running node supplies the copy. | One response body up to 64 KiB under the 100 MB host-cache ceiling. A replacement overwrites the slot and a timer clears it at expiry. The separate HTTPS responder budgets up to half of available RAM and visible cgroup headroom at launch, with a 32 MiB base and 128 KiB per admitted connection. The configured default ceiling is 10,240 and actual admission can be lower or zero. |
| Node spot quotes | Durable quote records in the key-value store. With `FORTIS_SPLIT_PRICE_STORE=1`, an additional in-memory table keeps copies of committed quote records. | The optional cache has up to 4,096 slots, allocated in groups of 16. A collision replaces the previous occupant. A hit requires the full key, current store generation, and a valid deadline. A cleanup pass every five seconds frees empty groups. The RAM lifetime defaults to 60 seconds and is configurable. A miss can still read the durable record. |
| Node price authorization | A short-lived in-memory table of successful device lookups on the shared price authorization path. | The table has 4,096 fixed slots. On a lookup, entries aged 30 seconds or more require a new check. Credential mutations and store recovery can invalidate entries sooner. The node still applies device validity and policy on a hit. |

The 100 MB ceiling belongs to the host maintenance cache. Each node
service has its own budgets, and Node OS sets a separate memory limit for
the node container as a whole. The database's in-memory key index and the
operating system's filesystem cache also have distinct roles. The index
records where values live in the log, and the filesystem can retain
recently used pages. Neither is part of the HTTPS maintenance cache.

When the node restarts or rolls back to an earlier executable, its
in-memory tables start fresh. The persistent volume keeps committed
quotes and their timestamps. A durable quote still has to pass the
service's freshness rules when it is read again. The host's brief HTTPS
copy also expires on its own clock and is never written to the database.

## Follow a spot price through its lifetimes

The key is the canonical asset ID and fiat currency. Two authorized
requests for Bitcoin in USD may share a quote or an in-flight provider
fetch even if one also asks for Ethereum. A request in EUR needs its
own quote. A token contract includes its chain in the identity where
required. The ticker alone is insufficient to identify the asset.

1. The route validates the request and enforces its device policy. The
   optional in-process table can supply a committed quote record while
   the full key, storage generation and RAM deadline match. Otherwise,
   the node reads its durable price store.
2. The record has its own time rules. A fresh positive record answers
   directly. A stale positive record can answer with a stale flag and
   queue revalidation. A stored negative is a short-lived record of an
   upstream outcome for that ID. It suppresses repeated work and can
   take priority over an older last-known price.
3. A cold or expired quote needs provider work subject to bounded queues,
   deadlines and provider lanes. Concurrent requests can share work for
   matching IDs. If the lookup fails, the route can consider an eligible
   last-known value (the durable floor). Otherwise the result stays
   missing or the route reports unavailability. Neither state supplies
   a fabricated zero.
4. A valid provider result can be committed to durable storage. With
   the split store enabled, the committed result can be copied into RAM.
   Serving an old value cannot advance its source observation or its
   freshness deadline.

For an example with deterministic times, assume a new on-demand USD
quote uses the 30-second default freshness with no adjustment. At 15 s
an authorized wallet can get the fresh quote. At 45 s it can get the
same quote marked stale while the node attempts a shared refresh.
At 61 s, assuming the optional 60-second RAM lifetime was measured
from the original load, the RAM copy is ineligible. The durable quote
can still be within its stale window and can be loaded back into RAM
under its original data deadlines. After the stale window, the old
value is a possible fallback when a new read fails. The last-known
record itself has a deadline. Actual freshness may vary by provider
or warming schedule. Find the spot defaults and bounds in
[the spot cache constants](../src/prices/price_spot_cache.h) and the
fallback sequence in [provider fallback](price-provider-fallback.md).

The RAM deadline answers **how long to hold this in-process copy**.
The data deadline answers **whether and how a route can use the result**.
A second copy loaded from disk receives a new RAM deadline but keeps
the persisted timestamps and expiry. Cache expiry, warm refresh and
database expiry can therefore happen at different times.

## Read other live cache results

| Flow | What may be reused | Edge case to check |
| --- | --- | --- |
| Wallet address insight | A durable stale-while-revalidate result keyed by the resolved network and canonical address. | A cached EVM address with a different case can resolve to the same key. A failed refresh leaves the prior result inside its allowed stale window. Insight has no last-known floor after that window. |
| Regular wallet balance | A cached balance for the route's normalized lookup input. A successful balance read also updates its durable account snapshot. | On an eligible upstream failure, the route can fall back to a previous snapshot with its original time and a stale flag. Missing token results do not imply zero. Spot prices joined into the response have their own freshness. |
| Ethereum balance evidence | The node takes the independent evidence path for this protected read. | An unavailable or failed proof remains an evidence failure. An ordinary cached balance cannot stand in for the proof. |
| Discovery, token and OHLC data | Service-specific values in KV, plus bounded in-memory state for refresh coordination, retry backoff or short replay of a failed lookup. | A caller may see stale data while refresh runs. After the stale deadline, a failure hold can prevent repeated upstream calls without turning the failure into a successful result. |
| News | Cached feed results by variant and items by ID in KV. | An unknown item can have a cached null result. That differs from an upstream failure or an expired entry. |
| AI conversation | The live authenticated API can persist accepted conversation state and perform asynchronous work. | The host never replays a conversation answer. A durable acknowledgement or stored conversation is application state, governed by the conversation API. |

For example, a wallet can get a balance with `cache.hit: true` after
the node process restarts because the matching record lived on disk.
The value can still refer to an earlier block and time. Check `asOf`,
`stale`, and the source, block or finality fields provided by that route.
A true `cache.hit` in a live JSON body is separate from the HTTP
`X-Fortis-Cache: HIT` header issued by the maintenance responder.
[Balance and address behavior](../src/wallet/address_account_routes.cpp) ·
[Provider evidence and retained provenance](provider-evidence-plan.md#read-and-verify-the-balance) ·
[News route cache keys](../src/news/news_routes.h)

## What the node cleans in the background

Node OS owns the HTTPS response cache. Service caches live in the node
process. The service that owns a cache knows when a value expires, what
can still be used as a fallback, and whether a request is still using
it. Node OS can set the process's memory budget and pass configuration
through its environment controls.

| Memory used by requests | Cleanup |
| --- | --- |
| Optional spot-quote copies | The price worker checks every five seconds and releases empty groups. The configurable RAM lifetime applies here. [Quote settings](price-memory-store.md#automatic-ram-cleanup) |
| NEAR Intents token catalog | Node housekeeping releases the catalog's arena after the provider catalog's five-minute expiry. Requests copy the fields they use into their own arena while holding the catalog lock. |
| Robinhood issuer assets, corporate actions, and reference quotes | Node housekeeping drops expired catalog and action snapshots and frees expired quote payloads in the stock and token services. A request that already holds a snapshot can finish with it. A pending request sharing a provider result keeps that result until it can finish. |
| Robinhood data in the spot-price worker | The worker clears expired fixed slots on its own five-second pass. It retains a catalog that an active provider batch still needs. |
| Robinhood prepared-trade tickets | Node housekeeping prunes expired tickets even without a new trade. An active submit owns a separate copy, and an expired ticket cannot be claimed again. |
| Device authorization and Play Integrity | Node housekeeping clears expired positive device entries, expired replay digests, and OAuth tokens at their refresh deadline. The fixed tables stay allocated for reuse. Replay protection keeps its original acceptance window. |
| Discovery, token and OHLC retry and miss-replay holds | Node housekeeping clears elapsed holds from fixed-size tables. The tables stay allocated for reuse. |

Node housekeeping runs about every five seconds on the existing status
sampler. If a request holds a cache lock, housekeeping skips that cache
until the next pass. Each route still checks the original deadline when
deciding whether a cached item can answer a request.

The audit also distinguishes caches from other memory used by requests.
Discovery, wallet and news store many cached results in the persistent
KV store, with their own expiry and compaction. Per-request JSON arenas
are released when their work finishes. Fixed serialization buffers,
published read models, startup pages and outbound TLS trust bundles
already have bounded storage or a process lifetime. They are not
variable-size expired responses that a timer can free. This cleanup
does not impose a process-wide memory ceiling or guarantee an immediate
drop in reported resident memory.

A cache can become unreadable at its deadline before the periodic
pass frees its payload. This is expected. Durable KV expiry has a
separate sweeper. A logical expiry does not physically remove old
bytes from the append log until the storage maintenance policy
reclaims them. [Storage and durability](architecture.md#5-storage)

## Diagnose freshness and memory

1. **Identify the layer.** For a maintenance replay, look for
   `X-Fortis-Cache: HIT` and `Age` and compare the keeper counters across
   the update window. For a live service, interpret the response fields
   and route policy. Normal live traffic never increments the maintenance
   hit count.
2. **Check provenance and deadlines.** A cache hit can carry an older
   observation than the latest upstream result. Look for a stale flag,
   the original observation time, and source metadata where available.
   An HTTP 200 can still contain missing IDs. Hitting an entry never
   proves that its provider is healthy right now.
3. **Compare the right memory readings.** Host `bodyBytes` measures
   maintenance payload copies. The responder limit budgets its process,
   including TLS and connection state. The host's reported current
   memory covers a wider scope and can include the live worker, KV
   index, filesystem pages, active requests and other processes. There
   is no shared 90 MB trigger that makes the host free all request
   memory before 100 MB. Track trends after requests finish, alongside
   the scopes and budgets in [resource budgets](resource-budgets.md).
4. **Expect a cold-memory restart.** The replacement worker starts with
   empty RAM caches and can load eligible durable values. Expect more KV
   or provider work for cold keys. Rolling back the binary leaves
   acknowledged writes in the compatible volume. Restoring from backup
   is a separate action and can return data to an older point in time.
5. **Use the right control.** `fortis cache purge` affects the Node OS
   maintenance copy only. To change the optional quote RAM lifetime, use
   the documented environment setting and the node rollout behavior for
   startup settings. Each service owns its individual expiry policy.
   [Quote cache configuration](price-memory-store.md#automatic-ram-cleanup)

| Risk | How the implementation bounds it |
| --- | --- |
| Accidentally serving personalized data to another client | The maintenance matcher rejects authorization, cookies, unrecognized request headers and all paths except the exact public feature document. The live price route still checks access before reading shareable quote data. |
| Bursts against a cold or expired key | Shared provider work, bounded queues, backoff and lane admission limit duplicated lookups. A full lane can still make data unavailable. |
| Mistaking an old result for a current balance or executable | Preserve source age and stale flags on live data. A maintenance hit can briefly reflect the previous worker or a candidate that just failed. Check live readiness and deployment status for runtime identity. |
| Expecting cleanup to make resident memory drop immediately | Fixed tables remain allocated, in-flight owners can finish, and freed blocks can be kept for allocator reuse. Cache cleanup reduces retained data within its own layer. |
| Mistaking rollback for cache or storage restoration | The replacement process rebuilds in-memory state from current compatible durable storage and providers. Cached responses do not acknowledge writes or reconstitute lost data. |

## Verify the behavior

- For host hit, miss and bypass behavior, use the Node OS Docker smoke
  test. It also verifies responder admission and budget under a memory
  cap and the signed update and rollback paths.
  [Node OS Docker walkthrough](https://github.com/FortisNet/node-os/blob/main/docs/maintenance-cache.md#repeat-the-docker-test)
- For changes to node cache logic, start with the relevant cache tests
  and the repository's build and test commands. The spot test covers
  record states and RAM expiry, the OHLC policy test covers bounded
  retry policy, and the contract test covers freshness boundaries, durable cache reads after reopening, and retry policy.
  [Spot tests](../tests/price_spot_cache_test.cpp) ·
  [OHLC policy tests](../tests/ohlc_cache_policy_test.cpp) ·
  [Cache contract tests](../tests/cache_contract_test.cpp) ·
  [Build and test](../README.md)

For settings and implementation details, see
[Node OS maintenance cache and Docker walkthrough](https://github.com/FortisNet/node-os/blob/main/docs/maintenance-cache.md),
[price store and in-memory quote cache](price-memory-store.md), and
[storage and durability](architecture.md#5-storage). For the current
limits, see the [quote cache implementation](../src/prices/price_spot_cache.cpp)
and [device authorization implementation](../src/auth/device_auth.cpp).
