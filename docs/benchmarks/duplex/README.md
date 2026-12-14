# FortisWire mixed duplex regression

13 December 2026 · Apple M3 Max · Linux ARM64 Docker VM · OpenSSL 3.5.10

**The final executable passed the existing 1% mixed-throughput check in both runs.** Each run compares automatic mode with batch-only mode on the same executable. The [previous candidate](../hardware/README.md) missed the duplex threshold at one queue, then two queues. This is a local supervised-worker test with accelerated AES on both sides. The Android internet exit uses a separate, single-packet worker. See the [Flutter gateway results](android.md) for both cipher tests.

## Why shorter turns help

The generator sends 32 packets in each direction before checking delivery. A worker that spends its whole turn reading from TUN delays its first encrypted send. A long receive turn can similarly postpone outgoing packets. The [adaptive controller](../../../vpn/fortiswire/include/fortiswire/adaptive.hpp) now caps the next turn after a mixed sample at eight inner packets for sends or eight encrypted records for receives. Each side observes its own direction. Smaller budgets still apply. A uniform multi-packet sample removes the cap and normal idle reset clears it.

The [worker](../../../vpn/fortiswire/include/fortiswire/worker.hpp) looks up the handle and calculates the encoding budget once per bounded automatic send turn. It still validates each member, checks the lease before each record and lets the transport enforce its current lifetime and MTU on every write. A failed drain may have sent a prefix. The supervisor ends that session without replaying the input.

## Results

Each row represents three batch-only and three automatic trials. Rates show batch → automatic. CPU changes are per packet. The [guard](../../../vpn/bench/guard_mixed.py) checks the unrounded throughput ratio for all four mixed cases.

| Run | Queues | Mixed Gb/s | Duplex Gb/s | Duplex change | Duplex CPU change | Duplex p99 µs |
|---|---:|---:|---:|---:|---:|---:|
| [First](paired.md) | 1 | 2.336 → 2.413 | 1.795 → 1.973 | +9.9% | +6.1% | 176 → 175 |
| First | 2 | 3.210 → 3.254 | 2.357 → 2.593 | +10.0% | +1.1% | 174 → 138 |
| [Repeat](repeat.md) | 1 | 2.378 → 2.377 | 1.834 → 1.966 | +7.2% | +9.0% | 173 → 170 |
| Repeat | 2 | 3.008 → 3.220 | 2.379 → 2.496 | +4.9% | +5.9% | 147 → 177 |

**Tradeoff.** Returning to the poll loop more frequently uses extra CPU. Two-queue p99 also rose on the repeat. No latency or CPU improvement is claimed. Measure on the deployment CPU with a broader packet distribution before extrapolating to production.

[First observations](paired.csv) · [Repeat observations](repeat.csv) · [First counters](paired-counters.txt) · [Repeat counters](repeat-counters.txt) · [Binary SHA-256](worker.sha256)

## Alternatives measured

The runner, workload and budget stayed the same. These trials informed the choice of cap.

- [Lookup reuse only](lookup.md) passed once but [the repeat](lookup-repeat.md) lost 1.55% and 1.52% on duplex.
- [Sixteen items](limit16.md) used less CPU than eight and passed once with +3.0% and +0.3% duplex throughput. The two-queue gain was small.
- [Twelve items](limit12.md) passed initially but [the repeat](limit12-repeat.md) missed two-queue duplex by reporting a 2.44% drop.

Each report has a corresponding CSV. Reproduce the retained configuration with the [paired runner](../point/README.md) and run the guard on both resulting CSVs. The [unit tests](../../../vpn/tests/worker.cpp) exercise stale handles, oversized turns, malformed members, capacity reuse and expiry after a successful prefix. [Controller tests](../../../vpn/tests/segmented.cpp) check transitions, sparse traffic and offload recovery.
