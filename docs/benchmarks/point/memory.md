# Memory and cipher cost in the single-packet worker

13 December 2026 · Apple M3 Max · Linux ARM64 VM · GCC 13.3 · OpenSSL 3.5.10

The [point worker](../../../vpn/include/point_worker.hpp) used a 48,000-byte packet pool and a 1,500-byte output buffer to send a single packet. The worker now finishes inbound delivery and reuses its 16 KiB receive buffer. It aligns the IP packet at byte 16 and writes the six-byte record header immediately before it. DTLS receives only that header and the validated packet. The first ten scratch bytes stay local.

This removes **49,500 bytes of local storage and one payload copy per send**. GCC's static stack estimate for the transfer function dropped from 66,896 to 17,392 bytes in fortis-link and to 17,408 bytes in fortiswired. The [unit test](../../../vpn/tests/unit.cpp) compares every UDP packet length from 28 through 1,420 bytes with the batch encoder. It also checks malformed headers, bad checksums, wrong addresses and oversized packets.

## What changed at runtime?

The [controlled run](pinned.csv) placed the generator and both workers on the same Linux vCPU to reduce scheduling variation. All other runs used default scheduling. The old build is from commit `fd6fce5`. Both use AES-128-GCM.

| Run | Server stack KiB | Client stack KiB | Pair p50 µs | Pair p99 µs | Combined worker CPU ms |
|---|---:|---:|---:|---:|---:|
| One vCPU, old | 76 | 78 | 18.33 | 38.17 | 161.74 |
| One vCPU, new | 28 | 28 | 18.58 | 37.33 | 161.98 |
| [Default scheduling](memory.csv), old | 78 | 76 | 48.79 | 68.81 | 289.88 |
| Default scheduling, new | 28 | 28 | 49.19 | 76.25 | 297.54 |
| [Repeat, default](repeat/memory.csv), old | 78 | 76 | 50.08 | 74.29 | 300.74 |
| Repeat, default, new | 28 | 30 | 50.83 | 73.87 | 303.84 |
| [Repeat, one vCPU](repeat/pinned.csv), old | 80 | 78 | 18.88 | 37.58 | 163.57 |
| Repeat, one vCPU, new | 28 | 30 | 19.29 | 37.48 | 168.32 |

The first default-scheduling comparison ran alongside integration tests. It showed 2.6% more CPU and 10.8% higher p99. The isolated default repeat showed 1.0% more CPU and 0.6% lower p99. All four comparisons showed slightly more CPU time for the new build (0.1–2.9%). Keep this as a memory optimisation and retest on physical devices before deployment.

Stack RSS measures the resident pages of the main thread's stack in each process. It excludes the heap, code, kernel memory and other threads. The point test runs two fortis-link processes in opposite roles. The server result cannot predict total RAM for a multi-client gateway. The [WireGuard comparison](../recheck/README.md) uses a different worker that still needs a batch pool.

**Why align the packet?** The initial in-place implementation started the packet at byte six. Its [first run](initial/memory.csv) and [repeat](initial/repeat/memory.csv) both reduced stack RSS, but p99 rose from 73.52 to 75.23 µs and from 77.92 to 86.62 µs respectively. The [one-vCPU check](initial/pinned.csv) also showed a rise from 36.69 to 39.69 µs. The aligned version kept the memory saving and avoided that increase in the one-vCPU comparison. The tests establish a memory saving. Timing varies too much to claim a speedup.

## Does changing the cipher help?

| OpenSSL CPU features | AES-128-GCM CPU ms | ChaCha20-Poly1305 CPU ms | ChaCha CPU change |
|---|---:|---:|---:|
| [Normal](native.csv) | 290.62 | 309.23 | +6.4% |
| [NEON only](neon.csv) | 424.13 | 296.22 | −30.2% |
| [Normal, repeat](repeat/native.csv) | 294.11 | 300.96 | +2.3% |
| [NEON only, repeat](repeat/neon.csv) | 407.24 | 310.40 | −23.8% |

The [earlier native comparison](initial/native.csv) and [repeat](initial/repeat/native.csv) also disagreed on the fastest suite by CPU. Restricting OpenSSL to NEON on the same processor gave ChaCha20-Poly1305 a [26%](initial/neon.csv) and [23%](initial/repeat/neon.csv) reduction in combined worker CPU. These are whole worker measurements with an artificial feature mask. The [primitive tests](../recheck/ciphers.md) isolate cryptographic cost. The [current DTLS policy](../../FortisWire.md#cipher-selection) uses both suites. The benchmark pins each cipher separately for comparison.

## How to read and reproduce the trials

The [driver](../../../vpn/point/memory_check.py) starts two fresh workers with disposable identities, connected UDP sockets on loopback and Unix datagram adapters. Both directions submit an oversized datagram with a valid MTU-sized prefix. The next received packet must match the next valid packet exactly. Each trial then checks 200 warm-up pairs and 10,000 timed pairs of simultaneous opposing packets cycling through 28, 64, 128, 512, 1,024 and 1,420 bytes.

Each value is the median of six trials per build with alternating order. Pair time includes both adapter sends and both receives. It is not an internet round trip. CPU counts user and system time of both children from startup through cleanup, including authentication and warm-up. The Python driver is excluded from CPU. Stack RSS comes from the stack mapping in /proc/PID/smaps after traffic. The lab uses neither TUN nor public traffic for these measurements.

From the node repository with the [offline builder](../../../vpn/README.md), the verified OpenSSL archive, baseline Git history and Python 3.10 or later, run on native Linux ARM64. Choose an available CPU index or omit POINT_TEST_CPU for normal scheduling alone. The [runner](../../../vpn/point/run-memory.sh) creates fixed-suite variants inside its disposable container. It never installs a binary.

```sh
POINT_TEST_CPU=2 sh vpn/point/run-memory.sh /tmp/point-new
python3 -B vpn/point/memory_report.py /tmp/point-new
python3 -B vpn/point/test_memory_report.py
```
