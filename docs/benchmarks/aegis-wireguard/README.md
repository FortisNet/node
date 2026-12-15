# FortisWire with AEGIS-128L and native Linux WireGuard

15 December 2026 · Apple M3 Max · ARM64 LinuxKit 6.12.5 · 3 trials per workload

[Interactive charts](comparison.html) · [Raw observations](raw.csv) · [Medians and ranges](median.csv) · [Earlier DTLS run](../recheck/README.md)

## Results

FortisWire delivered **2.521 Gb/s** against **0.923 Gb/s** for kernel WireGuard on mixed 64-packet bursts. That was **2.73× the throughput**, with 42% lower estimated CPU use and 68% shorter p99 burst completion time. WireGuard used less measured memory.

Each pair is **FortisWire / WireGuard**. The ratio uses the unrounded throughput medians. The first four rows measure unconstrained bursts.

| Workload | Gb/s | Throughput ratio | Estimated busy cores | p99 µs | RAM increase MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Mixed × 64 | 2.521 / 0.923 | 2.73× | 1.593 / 2.760 | 166.4 / 513.9 | 9.03 / 0.91 |
| Mixed × 16 | 1.578 / 0.585 | 2.70× | 1.240 / 2.107 | 68.3 / 182.5 | 9.32 / 0.95 |
| 64 bytes × 64 | 0.299 / 0.088 | 3.39× | 1.400 / 2.593 | 220.7 / 577.0 | 9.29 / 0.94 |
| 1,400 bytes × 64 | 3.805 / 1.778 | 2.14× | 1.560 / 2.906 | 343.7 / 634.8 | 9.17 / 0.82 |
| 100 Mb/s paced × 16 | 0.100 / 0.100 | — | — | 516.8 / 958.5 | 9.01 / 0.70 |
| 100 Mb/s trains × 64 | 0.100 / 0.100 | — | 0.126 / 0.387 | 596.0 / 1027.5 | 9.11 / 0.76 |
| 64-byte RTT | 0.016 / 0.012 | — | — | 106.0 / 115.2 | 8.75 / 0.91 |

At the same 100 Mb/s target, the train workload used **0.126 / 0.387 estimated busy cores** for FortisWire and WireGuard respectively, a 67% reduction. Each trial delivered 98,304 packets in groups of 4,096 with a pacing wait after each group.

Mixed × 64 throughput ranged from 2.217 to 2.796 Gb/s for FortisWire and 0.572 to 0.936 Gb/s for WireGuard. For isolated 64-byte packets, median round-trip times were 61.3 / 90.7 µs. Extra loopback bytes per 100 inner bytes were 5.48 / 10.87 for mixed × 64.

## What was measured

The [traffic generator](../../../vpn/bench/compare.cpp) sent the same inner IPv4 UDP workload in both directions, alternating direction after each burst. Both endpoints ran inside one isolated Linux network namespace with loopback transport and a 1,420-byte tunnel MTU. The host had AES and PMULL instructions. WireGuard used the native Linux driver and wireguard-tools 1.0.20250521. The comparison image supplied tools only. Neither the Mac's system routes nor the London gateway participated.

FortisWire used two [supervised Linux workers](../../../vpn/src/fortiswire.cpp) at revision `8a45c80` with one TUN queue per endpoint and automatic batching. DTLS authenticated the peers. The [loopback profile](../../../vpn/include/aegis_lab.hpp) required AEGIS-128L for application records, with pinned libaegis 0.9.1 and OpenSSL 3.5.10. The [handshake](../../../vpn/include/session.hpp) fails if the peer does not select the extension. This is a test build. The standard client and gateway still have a separate DTLS cipher policy.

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
sh vpn/bench/run-compare.sh > "$work/raw.csv"
python3 -B vpn/bench/compare_report.py < "$work/raw.csv" > "$work/median.csv"
python3 -B vpn/bench/compare_html.py --aegis < "$work/raw.csv" > "$work/comparison.html"
python3 -B vpn/tests/compare_report_test.py
```

The script verifies the library commit before compiling. The [Alpine 3.23 image](../../../vpn/bench/Dockerfile.compare) used GCC 15.2.0 for this run. Package versions may change on rebuild. The runner starts WireGuard first in trials 1 and 3 and reverses the order for trial 2. Each protocol and trial gets fresh namespaces for the main, fixed-size and equal-rate groups.
