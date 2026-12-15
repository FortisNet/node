# FortisWire with AEGIS-128L and native Linux WireGuard

15 December 2026 · Apple M3 Max · ARM64 LinuxKit 6.12.5 · 3 trials per workload

[Interactive charts](comparison.html) · [Raw observations](raw.csv) · [Medians and ranges](median.csv) · [Earlier DTLS run](../recheck/README.md)

## Results

FortisWire delivered **2.571 Gb/s** against **0.970 Gb/s** for kernel WireGuard on mixed 64-packet bursts. That was **2.65× the throughput**, with 44% lower estimated CPU use and 70% shorter p99 burst completion time. WireGuard used less measured memory.

Each pair is **FortisWire / WireGuard**. The ratio uses the unrounded throughput medians. The first four rows measure unconstrained bursts.

| Workload | Gb/s | Throughput ratio | Estimated busy cores | p99 µs | RAM increase MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Mixed × 64 | 2.571 / 0.970 | 2.65× | 1.573 / 2.806 | 147.7 / 489.1 | 9.20 / 0.91 |
| Mixed × 16 | 1.633 / 0.635 | 2.57× | 1.273 / 2.220 | 64.8 / 176.4 | 9.11 / 0.74 |
| 64 bytes × 64 | 0.408 / 0.106 | 3.87× | 1.500 / 2.587 | 113.9 / 490.4 | 9.32 / 0.84 |
| 1,400 bytes × 64 | 4.423 / 2.182 | 2.03× | 1.533 / 2.999 | 209.0 / 508.8 | 8.88 / 0.98 |
| 100 Mb/s paced × 16 | 0.100 / 0.100 | — | — | 460.8 / 738.5 | 9.18 / 1.02 |
| 100 Mb/s trains × 64 | 0.100 / 0.100 | — | 0.131 / 0.403 | 972.0 / 1172.7 | 9.01 / 0.97 |
| 64-byte RTT | 0.015 / 0.012 | — | — | 85.2 / 110.5 | 8.76 / 0.73 |

At the same 100 Mb/s target, the train workload used **0.131 / 0.403 estimated busy cores** for FortisWire and WireGuard respectively, a 68% reduction. Each trial delivered 98,304 packets in groups of 4,096 with a pacing wait after each group.

Mixed × 64 throughput ranged from 2.521 to 2.572 Gb/s for FortisWire and 0.692 to 0.977 Gb/s for WireGuard. For isolated 64-byte packets, median round-trip times were 67.8 / 91.3 µs. Extra loopback bytes per 100 inner bytes were 5.49 / 10.87 for mixed × 64.

## Memory profile

**The worker binary shrank, but this run showed no measurable RAM savings.** The [previous run](../aegis-wireguard/README.md) recorded a median 9.03 MiB cgroup increase for mixed × 64 (8.98–9.51 MiB). The repeat measured 9.20 MiB (9.03–9.32 MiB). The ranges overlap. The previous and current throughput ranges overlap as well.

The [component samples](memory.csv) use cgroup v2 `memory.stat` before tunnel setup and after each workload. Across both FortisWire endpoints and the generator, mixed × 64 median increases were 2.71 MiB anonymous, 5.40 MiB file cache and 0.30 MiB kernel memory. The kernel updates these counters separately from `memory.current`, so their sum can differ from the total. File-backed pages are potentially reclaimable. This measurement cannot establish how much RAM one more user consumes.

Stripping the static benchmark worker and discarding unused sections reduced the file from 20,762,512 to 5,861,264 bytes (72%). The release build already stripped symbols. The direct-record path now skips the DTLS segmentation filter, which otherwise reserves up to 47,104 bytes for transmit and 65,536 for receive per worker. These are upper bounds on allocation, not measured resident pages. AEGIS uses direct datagram reads, which cannot split coalesced datagrams. The DTLS path keeps its existing acceleration.

For server sizing, separately profile the multi-device [shared gateway](../../../vpn/include/shared_gateway.hpp) at fixed concurrency and traffic levels. The supervised pair here runs two isolated processes.

## What was measured

The [traffic generator](../../../vpn/bench/compare.cpp) sent the same inner IPv4 UDP workload in both directions, alternating direction after each burst. Both endpoints ran inside one isolated Linux network namespace with loopback transport and a 1,420-byte tunnel MTU. The host had AES and PMULL instructions. WireGuard used the native Linux driver and wireguard-tools 1.0.20250521. The comparison image supplied tools only. Neither the Mac's system routes nor the London gateway participated.

FortisWire used two [supervised Linux workers](../../../vpn/src/fortiswire.cpp) at revision `1ed7eeb` with one TUN queue per endpoint and automatic batching. DTLS authenticated the peers. The [loopback profile](../../../vpn/include/aegis_lab.hpp) required AEGIS-128L for application records, with pinned libaegis 0.9.1 and OpenSSL 3.5.10. The [handshake](../../../vpn/include/session.hpp) fails if the peer does not select the extension. This is a test build. The standard client and gateway still have a separate DTLS cipher policy.

The two paths differ in batching, scheduling, framing and cryptography. This comparison cannot attribute a throughput difference to the cipher alone. The earlier run used another toolchain and TLS library. Neither run establishes end-user speeds, production capacity or performance on mobile devices.

## Reading the measurements

- Mixed sizes repeat 64, 128, 256, 512, 1,024 and 1,400 bytes including IP and UDP headers. Throughput counts these inner bytes. Each workload warms up for 192 cycles. The generator rejects late, missing, duplicate, out-of-range and incorrectly sized packets.
- Burst latency measures delivery of the entire burst. RTT measures two sequential single-packet transfers in opposite directions. The runner collects at least 1.5 seconds per unconstrained trial. Each value is the median of three trial statistics.
- CPU estimates include both endpoints, kernel work and the generator. The runner subtracts a 750 ms VM-wide background sample. Guest tick accounting is too coarse for reliable isolated-packet and evenly paced CPU comparisons.
- RAM is the change in cgroup v2 `memory.current` from before setup to after each workload. Workers persist within each group. Shared kernel allocations can be missed. Do not interpret the difference as per-user memory.
- Loopback byte counters in the CSV and charts include encapsulation and may reflect grouping before segmentation. They cannot establish physical bandwidth overhead or cloud billing.

## Reproduce

Run from the Node repository on an idle AES-capable ARM64 Linux VM or Docker Desktop with kernel WireGuard and TUN. The image build and library checkout need network access. All compilation of the worker and all test traffic use containers with external networking disabled. The native control also checks both WireGuard peer transfer counters.

```sh
set -eu
work=$(mktemp -d)
docker build -t fortiswire-compare:local - < vpn/bench/Dockerfile.compare
git clone --depth 1 --branch 0.9.1 https://github.com/aegis-aead/libaegis.git "$work/src"
export BUILDER=fortiswire-compare:local NODE_OS=fortiswire-compare:local
export FW_AEGIS_SOURCE="$work/src"
FW_**The worker binary shrank, but this run showed no measurable RAM savings.** The [previous run](../aegis-wireguard/README.md) recorded a median 9.03 MiB cgroup increase for mixed × 64 (8.98–9.51 MiB). The repeat measured 9.20 MiB (9.03–9.32 MiB). The ranges overlap. The previous and current throughput ranges overlap as well.

The [component samples](memory.csv) use cgroup v2 `memory.stat` before tunnel setup and after each workload. Across both FortisWire endpoints and the generator, mixed × 64 median increases were 2.71 MiB anonymous, 5.40 MiB file cache and 0.30 MiB kernel memory. The kernel updates these counters separately from `memory.current`, so their sum can differ from the total. File-backed pages are potentially reclaimable. This measurement cannot establish how much RAM one more user consumes.

Stripping the static benchmark worker and discarding unused sections reduced the file from 20,762,512 to 5,861,264 bytes (72%). The release build already stripped symbols. The direct-record path now skips the DTLS segmentation filter, which otherwise reserves up to 47,104 bytes for transmit and 65,536 for receive per worker. These are upper bounds on allocation, not measured resident pages. AEGIS uses direct datagram reads, which cannot split coalesced datagrams. The DTLS path keeps its existing acceleration.

For server sizing, separately profile the multi-device [shared gateway](../../../vpn/include/shared_gateway.hpp) at fixed concurrency and traffic levels. The supervised pair here runs two isolated processes._REPORT=1 sh vpn/bench/run-compare.sh > "$work/raw.csv" 2> "$work/profile.log"
python3 -B vpn/bench/memory_report.py < "$work/profile.log" > "$work/memory.csv"
python3 -B vpn/bench/compare_report.py < "$work/raw.csv" > "$work/median.csv"
python3 -B vpn/bench/compare_html.py --aegis < "$work/raw.csv" > "$work/comparison.html"
python3 -B vpn/tests/compare_report_test.py
python3 -B vpn/tests/memory_report_test.py
```

The script verifies the library commit before compiling. The [Alpine 3.23 image](../../../vpn/bench/Dockerfile.compare) used GCC 15.2.0 for this run. Package versions may change on rebuild. The runner starts WireGuard first in trials 1 and 3 and reverses the order for trial 2. Each protocol and trial gets fresh namespaces for the main, fixed-size and equal-rate groups.
