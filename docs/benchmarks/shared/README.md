# Shared session routing and mixed traffic

13 December 2026 · ARM64 Linux Docker VM · local, isolated traffic

## Shared engine

The [Linux engine](../../../vpn/include/session_engine.hpp) owns a bounded IPv4 allocation and a single epoll receiver. A trusted controller supplies each peer's assigned destination, lease, policy and pinned certificate. The receiver uses the worker generation and slot as the epoll event tag. It rejects generation overflow. The previous separate table used a 16-byte handle and 4-byte serial plus alignment, or 24 bytes per slot on this ABI. Removing it saves 240,000 bytes of table storage at 10,000 slots. This is a layout calculation, independent of allocator and resident memory measurements.

[Raw results](engine.txt) · [Driver](../../../vpn/bench/engine.cpp)

| Sessions | Setup ms | Exchange ms | Combined peak KiB |
|---:|---:|---:|---:|
| 100 | 77.41 | 0.44 | 18,400 |
| 1,000 | 768.81 | 7.61 | 111,068 |
| 10,000 | 7,702.05 | 83.39 | 1,038,300 |

Run `sh vpn/lab.sh engine` from the Node checkout. The single process creates real loopback DTLS associations with shared test credentials, one unique inner address per peer, a shared server worker and simulated clients. Each peer receives one 256-byte packet, replies once and is revoked. The test checks slot, payload sequence, duplicate delivery and route removal. Exchange time excludes setup and revocation. Peak RSS includes the clients, test harness and server. It cannot establish server-only RAM, sustained throughput, distinct user identities or cloud capacity. This engine is a separate Linux fixture. The standalone supervised TUN process still handles one association per queue.

## Mixed-traffic qualification

The [retained implementation](../../../vpn/include/segmented_io.hpp) places ordinary datagrams directly in the OpenSSL input buffer once GRO is enabled. It preserves remaining segments when a receive returns an aggregate. The same executable was used for batch and automatic processing. Each configuration used three trials with the [previous workload](../adaptive/README.md).

- [Retained trial medians](paired.md) · [72 observations](paired.csv) · [Counters](counters.txt). Worker SHA-256 `7c8d50407abf3c6a39981177ed9131976ce6388f1536682a29a15924a69b6abe`. Automatic mixed throughput changed by +0.2% and +2.2% on one and two queues respectively. Mixed duplex changed by −1.02% and −0.7%. The one-queue case misses the 1% limit even though the rounded table displays −1.0%. Large 1,400-byte bursts used 24.4% and 22.6% less worker CPU per packet.
- [Alternative medians](paired2.md) · [72 observations](paired2.csv) · [Counters](counters2.txt). Worker SHA-256 `cde4a30a4f1afc5d33898b3481b78fb7aed473b78f4e5306e2be7f8df3f34e5f`. Skipping receive classification after the first GRO decision and reusing a poll timestamp missed the budget in three cases. That variant was dropped.

Neither run proves an improvement independent of scheduler noise. Use `--batch` for mixed traffic pending longer tests on independent hosts. This historical build misses the automated gate. See the [subsequent worker](../point/README.md). Reproduce with the [paired commands](../worker/README.md#automatic-processing-versus-batching-alone).
