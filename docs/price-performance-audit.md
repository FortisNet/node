# Price serving and storage: audit findings

This document records the findings of a design audit of the price routes and the store beneath them, the design decisions that followed, and the measurements that support them. Developers who change deadlines, caches or locking on the price path should read it to learn why the current values were chosen.

The current design is described in [price-snapshot.md](price-snapshot.md), [price-memory-store.md](price-memory-store.md) and the [architecture overview](../docs/architecture.md). This document explains the reasons.

## The price path

```mermaid
flowchart TB
  subgraph HTTP["HTTP"]
    A["Pending queue, 256 by default"] --> W["4 workers, more under load"]
    H["Response handoff: 16 total, at most 12 for spot"]
  end
  subgraph SNAP["Snapshot route, no route lock"]
    SR["GET /v1/prices/snapshot"]
    SV["Snapshot view: one immutable generation, at most 8 KiB"]
    SP["Publisher: every 1 s or at a quote boundary"]
    SP --> SV
    SR -->|"copy"| SV
  end
  subgraph SPOT["Spot route, no route lock"]
    PR["GET /v1/prices: cached answer first"]
    PO["Spot provider owner: 8 requests, 4 s to answer"]
    PL["Provider lanes: CoinGecko 24 a minute, breaker opens on 429"]
    PR --> PO --> PL
  end
  subgraph AUTH["Device authorization"]
    AC["Authorization cache: 4,096 slots, 30 s"]
    AU["Two reads of the device store"]
    Q["Quota counters in memory: 32 growing shards, up to 262,144 slots per minute"]
    ROT["Rotate and revoke: conditional write, cache entry invalidated around it"]
    AC -->|"miss"| AU
  end
  subgraph KV["Store: one mutex for reads and writes"]
    AP["Append frame, sync, update index"]
    SW["Sweeper: every 10 s, 256 rows, compaction slices"]
  end
  W --> SR
  W --> PR
  W --> ROT
  SR --> AC
  PR --> AC
  PR -->|"miss: reserve 5 s"| H
  PO --> H
  AU --> KV
  ROT --> AP
  PO -->|"quotes and series, one frame"| AP
  SW --> KV
```

## Findings and decisions

**1. The snapshot expired as a whole when its first quote became stale.** The view used to become invalid at the earliest freshness deadline of its six quotes. Until the publisher delivered a new generation, requests found no snapshot and received `503`. In one measured run, 20 snapshot requests failed this way.

Decision: the view computes each quote's `stale` flag itself and changes the `ETag` at the transition. A generation stays valid until its hard expiry.

**2. The spot route waited longer than its clients.** The route reserved a response slot for 30 seconds and gave the provider owner 29 seconds. The client gave up after 15 seconds, so slots were held for clients that had left.

Decision: an interactive spot request reserves five seconds and the owner must answer within four. Snapshot and split-store deployments check the cache first. When admission fails, every deployment can still answer a small batch from available cache values. At most 12 of the 16 response slots can be tied up by spot, leaving four for other asynchronous routes.

**3. A lost response to a rotation or revocation makes the credential's state unknown to the client.** In one run the proxy in front of the node logged client disconnects on mutation requests, and the retries of those requests then failed with `401`. That pattern fits a mutation that was committed while its response was lost.

Decision: this is inherent in a committed write whose acknowledgment is lost, and the server does not hide it. A client that loses the response to a rotation must treat the old token as possibly invalid. Load tools exclude such credentials from later steps and check that each token works before a run.

**4. Without a provider key, the provider's rate limit sets the freshness.** A node without a CoinGecko key received `429` answers. The lane's breaker opens on `429`, and the price path then serves the last known value with the `stale` flag set.

Decision: keep this behavior, and add independent fallback providers ([price-provider-fallback.md](price-provider-fallback.md)). A provider key and enough quota improve freshness; how much must be measured with that configuration.

**5. Snapshot authorization had its own limit of two concurrent requests.** During a burst this limit refused requests that would have been cache hits.

Decision: the limit was removed. The pool of HTTP workers already bounds concurrent authorization: at most `FORTIS_HTTP_MAX_WORKERS`, which is four per processor (from 8 to 32) on a host that does not set it. Snapshot and spot reads share one authorization cache with a 30-second lifetime, bound to the store generation and invalidated by rotation and revocation.

**6. Price writes and device authorization shared one store.** Each write syncs the file while holding the store mutex, and reads wait for that mutex. Price cache writes therefore delayed authorization, and the reverse.

Decision: `FORTIS_SPLIT_PRICE_STORE` gives prices their own store and an in-memory quote cache ([price-memory-store.md](price-memory-store.md)).

## Priorities that remain

1. Serve price reads from a read model in memory that provider batches feed, including popular contract tokens. Keep provider identity, observation time, freshness, hard expiry and the last usable value together.
2. Measure the queue in front of the workers, provider connect and response times, and the sizes of durable write groups separately from client latency. Compare settings only with the same warm-up and with verified credentials.
3. Let reads proceed while a write syncs, for example with an index generation that has a safe lifetime. Reconsider a dedicated commit thread and a batching window when there are enough concurrent durable writes to form groups.

## Measurement: group commit on and off

Measured in November 2026 on a cloud virtual machine with one vCPU, with an external client that opened a new TLS connection for every request and gave up after 15 seconds. A reverse proxy terminated TLS in front of the node in this setup.

The same program and the same cohort of 100 devices ran three bursts per mode in four blocks, in the order off, on, on, off. Each block started with the same restart, warm-up and credential check. Client latencies were pooled before percentiles were computed.

| Observation | Group commit off | Group commit on |
| --- | --- | --- |
| Acknowledged device writes | 30 | 24 |
| Durable frames and syncs | 30 and 30 | 24 and 24 |
| Spot requests answered `504` at the handoff deadline | none reported | 8 |
| Device requests without a response before the client gave up | none reported | 4 |
| Snapshot requests refused by the authorization limit (finding 5) | 1 | 0 |
| Snapshot requests refused for lack of a generation | 0 | 0 |

- Every spot response with status 200 contained all requested IDs, and each contained at least one stale quote.
- For the eight `504` answers, the proxy reached the node within 9 ms and then waited about 5.57 s. The delay was inside the node, including its queue.
- Every acknowledged write made the old token unusable.
- Background writes can add to the frame and sync counts.

The run did not show a benefit from group commit: the number of syncs equaled the number of frames in both modes, and the mode with group commit completed fewer writes. Group commit is off by default ([kv-group-commit.md](kv-group-commit.md)).

Client latency in these runs includes connection and TLS setup. The runs did not record enough timing to divide it between TLS, the proxy and the node.

## Reproduce the 10,000 quote reads per second test

Run the price route fixture with an unused loopback port:

```sh
make build/fortis_node_price_route_test
python3 tests/price_scale_load_test.py build/fortis_node_price_route_test --port 18080
```

The driver offers 1,700 requests per second in two 36-second phases from
50,000 enrolled test devices. It splits the traffic evenly between the
snapshot and six-coin spot requests. The second phase also offers 30
cold lookups per second whose provider replies stall. The independent
Kraken collector has its own batch slot and outbound worker. It can
refresh quotes while both regular outbound workers are stalled, using
the same Kraken rate limit as on-demand fallback.

The test requires at least 10,000 fresh quotes delivered per second in
each phase, with all hot HTTP requests succeeding and at least 99.9%
containing all six fresh quotes. It also verifies the cold overload
replies and reports HTTP and scheduling latency separately.
It runs the native device authorization and pricing routes over loopback
HTTP, with a local TLS provider fixture. It measures the node's serving
path and leaves public ingress, real provider availability, and the
smallest supported host to separate capacity tests.

A Linux ARM64 Docker run with RAM-backed fixture storage delivered these
results at 10,200 offered quote reads per second:

| Phase | Fresh quote reads per second | Hot HTTP requests with six fresh quotes | Hot p99 |
| --- | ---: | ---: | ---: |
| Healthy providers | 10,199.2 | 61,200 of 61,200 | 22.44 ms |
| Cold lookups stalled | 10,199.7 | 61,200 of 61,200 | 12.61 ms |

During the stall, 942 of the 1,080 cold requests returned
`503 UNAVAILABLE` with `Retry-After: 1`. The other 138 returned the
existing `missing` result.
