# FortisWire queue and batching decision

Use **one adaptive queue** for the next efficiency trial. Use **two adaptive queues** when many independent flows need more throughput and additional CPU and memory are available. Keep fixed CPU assignment optional. The existing executable default stays available because sparse traffic did not show a consistent benefit. No kernel patch or protocol change is required for this work.

[All medians](summary.md) · [144 measurements](queues.csv) · [UDP experiment](segments.csv) · [Queue harness](../../../vpn/bench/queues.cpp)

## What changed

The [Linux process](../../../vpn/src/fortiswire.cpp) accepts an optional `--batch` after its role. It adapts independent receive and transmit budgets between one and 32 already-ready records or inner packets, then returns to the control channel and opposite direction. The Balanced limit remains four inner packets per encrypted record. The process does not wait to fill a group. Without this flag it handles one receive record and up to four outgoing packets per poll turn.

The supervisor creates two disposable interfaces. The first queue is exclusive and extra descriptors attach before the interface comes up. Each queue gets its own client process, server process, UDP socket pair and mutually authenticated DTLS session. The harness waits for all peer checks before activating any queue. There is no sharing of nonce, replay or OpenSSL state between queues. This is a multi-session lab topology. Independent hosts would need coordinated authorization, failure handling and renewal across all sessions.

## Results

Median of three trials for alternating 64-packet bursts over 64 flows. No affinity is set on the workers in this table. CPU includes both endpoints and excludes the generator. PSS apportions shared resident pages between processes.

| Queues | Adaptive | Gbit/s | Worker CPU µs/packet | PSS MiB | Burst p99 µs |
|---:|---|---:|---:|---:|---:|
| 1 | No | 2.053 | 3.164 | 8.676 | 165.750 |
| 1 | Yes | 2.349 | 2.700 | 8.674 | 142.167 |
| 2 | Yes | 3.056 | 3.407 | 12.028 | 111.583 |
| 3 | Yes | 2.758 | 4.459 | 15.165 | 144.167 |

One adaptive queue reduced CPU per packet by 14.7% and increased throughput by 14.4% over the one-queue control. Two adaptive queues increased throughput by 48.9% over the same control, with 7.7% more CPU per packet. On a single flow two adaptive queues gave 2.313 Gbit/s versus 2.317 for one. The two-queue result with 32 outstanding packets in each direction was 2.350 Gbit/s versus 1.856 for one adaptive queue.

Pinning two adaptive queues raised the 64-flow median to 3.102 Gbit/s but lowered the bidirectional result to 2.339. Sparse ping-pong on one unpinned queue used 22.541 versus 21.608 CPU µs per packet with adaptive versus fixed budgets. Single-flow burst p99 rose from 163.500 to 172.458 µs. Do not generalize these VM timings to customer hardware.

## Method

LinuxKit 6.12.5 ARM64, eight logical CPUs, GCC 13.3 -O3, static OpenSSL 3.5.10, AES-128-GCM. The tested executable SHA-256 was `0dc05f3b014c975a6ef82762efc8c1c7f444116b38b42132698ccc61eb9cf785`. The generator stays on the last allowed CPU. Pinned workers each use a distinct remaining CPU. Unpinned workers may run on any allowed CPU. The controller requires at least seven allowed CPUs for the full matrix.

Each configuration starts fresh processes. Each workload warms up for 128 cycles. Sparse trials time 4,096 sequential forward and reverse sends. Other trials time 1,536 groups of 64 packets. Width 32 means two 32-packet groups queued in opposite directions before receiving. Sizes rotate through 64, 128, 256, 512, 1,024 and 1,400 inner IPv4 bytes. The generator verifies sequence, direction, length, source address and port and rejects duplicates. All 10,911,744 timed packets passed. Cycle percentiles for bursts measure completion of the entire group. Worker CPU uses process clocks. PSS excludes kernel socket memory. The generator, virtual network and endpoints share one VM. There is no matched WireGuard comparison for this revision.

## UDP socket experiment

The [separate benchmark](../../../vpn/bench/segments.cpp) uses the image's system OpenSSL. It captures a group of equal-length records from the local test association. Before timing it checks every datagram and decrypts each recovered record through the original association. Timed runs move immutable copies on a separate loopback link, comparing all ciphertext bytes without feeding duplicates into the authenticated receiver. Linux [UDP_SEGMENT and UDP_GRO](https://man7.org/linux/man-pages/man7/udp.7.html) operate on complete datagrams here. The test rejects truncation and unexpected segment sizes.

Three trials, 1,024 warmup and 32,768 timed datagrams per case. Median socket CPU nanoseconds per datagram with 512-byte inner packets follow.

| Group | sendmmsg + recvmmsg | Segmentation + recvmmsg | Segmentation + GRO |
|---:|---:|---:|---:|
| 4 | 442.3 | 349.2 | 222.1 |
| 16 | 336.8 | 198.8 | 84.7 |
| 32 | 330.4 | 193.0 | 57.8 |

This excludes live encryption, queueing, TUN and physical NICs. Keep these options outside the executable until an OpenSSL transport adapter passes mixed-size, partial delivery, replay, loss, MTU and fallback tests. Never enable GRO on the existing datagram BIO without restoring record boundaries.

## Reproduction

Use the [disposable Docker lab](../../deployment/fortiswire.md) with the local OpenSSL archive. Run from node with a fresh output directory.

```sh
set -eu
out=$(mktemp -d)
sh vpn/build-fortiswire.sh "$out/package"
FW_BATCH_TEST=1 sh vpn/tests/fortiswire.sh "$out/package"
FW_QUEUE_RUN=1 sh vpn/tests/fortiswire.sh "$out/package" > "$out/queues.csv"
python3 -B vpn/bench/queue_report.py "$out/queues.csv" > "$out/summary.md"
sh vpn/lab.sh segments > "$out/segments.csv"
python3 -B -m unittest discover -s vpn/bench -p 'test_*.py'
```
