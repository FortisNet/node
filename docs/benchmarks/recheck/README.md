# FortisWire and native WireGuard on the same Linux VM

13 December 2026 · Apple M3 Max · ARM64 LinuxKit 6.12.5 · 42 observations

[Interactive comparison](comparison.html) · [Raw CSV](raw.csv) · [Medians and ranges](median.csv) · [Cipher experiments](ciphers.md) · [Packet path](../../FortisWire.md#4-linux-packet-path)

The supervised FortisWire worker completed bursts faster, with less CPU and lower tail latency in every burst case. **WireGuard had a smaller measured memory footprint.** The test compares two complete local forwarding paths, including different encryption, scheduling and packet grouping. It cannot isolate the contribution of any one change. It does not measure the Android exit or a public network.

## How much data can each path deliver?

Every pair below is **FortisWire / WireGuard**. Throughput counts inner IPv4 bytes including IP and UDP headers. The generator sends a burst, verifies all packets arrived, then reverses direction. Mixed traffic cycles through 64, 128, 256, 512, 1,024 and 1,400 bytes. Each row reports the median of three trials.

| Inner bytes × packets in flight | Gb/s | Throughput ratio | Estimated busy cores | p99 burst µs | Container increase MiB |
|---|---:|---:|---:|---:|---:|
| Mixed × 64 | 2.519 / 0.957 | 2.63× | 1.61 / 2.81 | 162 / 468 | 7.18 / 1.11 |
| Mixed × 16 | 1.314 / 0.612 | 2.15× | 1.16 / 2.17 | 70 / 175 | 7.17 / 0.88 |
| 64 × 64 | 0.422 / 0.115 | 3.68× | 1.36 / 2.65 | 106 / 434 | 6.93 / 0.71 |
| 1,400 × 64 | 4.421 / 2.353 | 1.88× | 1.43 / 3.09 | 202 / 476 | 7.18 / 0.96 |

For mixed × 64, throughput ranged from **2.390 to 2.613 Gb/s** for FortisWire and **0.583 to 1.023 Gb/s** for WireGuard. The ranges for all four burst throughput comparisons were disjoint. Three trials characterize this run only. The [previous local run](../worker/README.md) measured 2.424 and 0.903 Gb/s on mixed × 64, respectively.

## How much CPU is needed at the same rate?

The 100 Mb/s train workload sends 4,096 packets in 64-packet bursts before each pacing wait. Both paths delivered 98,304 packets per trial. The VM used **0.155 versus 0.417 estimated busy cores** after background subtraction, a 63% reduction. Median p99 burst completion was 913 versus 1,390 µs. At the same target with evenly paced bursts of 16, both paths delivered 100 Mb/s and p99 was 534 versus 792 µs. Timing quantization makes the evenly paced and isolated-packet CPU estimates unreliable.

For isolated 64-byte requests, two sequential transfers in opposite directions took a median 71 versus 95 µs, with p99 of 90 versus 115 µs. This round trip has a different meaning from the whole-burst completion time above.

## Throughput and bandwidth usage answer different questions

The [runner](../../../vpn/bench/compare.cpp) samples the isolated namespace's loopback transmit counter around each measured workload, after setup and warm-up. Divide that delta by delivered inner bytes to compare transfer volume for the same useful traffic.

| Traffic | FortisWire bytes per 100 inner bytes | WireGuard bytes per 100 inner bytes | FortisWire total byte difference |
|---|---:|---:|---:|
| Mixed × 64 | 106.64 | 110.87 | −3.8% |
| Mixed × 16 | 106.73 | 110.87 | −3.7% |
| 64 × 64 | 121.25 | 193.75 | −37.4% |
| 1,400 × 64 | 103.14 | 104.86 | −1.6% at loopback only |
| 64 × 1 | 210.94 | 193.75 | +8.9% |

For mixed × 64 the **extra** bytes decreased from 10.87 to 6.64 per 100 inner bytes, about 39% less overhead. The difference in **total** bytes is only 3.8%. A single 64-byte packet has no neighbor to share headers with. It costs 135 versus 124 bytes here.

When Linux passes a group of encrypted datagrams through loopback before segmentation, the counter can count shared headers once. For example, the 1,400-byte case recorded about 44 extra bytes per packet, below the 71 bytes of an individual unpadded IPv4/UDP/DTLS record with the FortisWire header. Do not use these counters to predict NIC traffic or cloud bills. Capture after segmentation on a separate host for that purpose.

## Memory and measurement limits

The memory delta uses cgroup v2 `memory.current` before setup and after each workload. The same processes persist through a group. FortisWire runs two userspace workers, while WireGuard runs in the kernel. The counter can omit shared kernel cost. The generator's RSS alone excludes the FortisWire workers. Neither measure gives a per-device cost. Use a connection-count sweep with host and cgroup accounting before sizing a server. The [shared-engine lab](../shared/README.md) examines an alternative with a different isolation model.

CPU comes from VM-wide busy ticks, including both endpoints, the generator and kernel work, less a 750 ms background sample. Ratios use unrounded medians. Cores per Gb/s is the median of per-trial ratios. Bursts run for at least 1.5 seconds and the evenly paced workload runs for four seconds. The runner rejects missing, duplicate or incorrectly sized packets. The [report validator](../../../vpn/bench/compare_report.py) verifies trial coverage, rates, latency ordering and counter consistency.

## Reproduce

Use the [offline Docker prerequisites](../../../vpn/README.md) on an otherwise idle Linux VM. Each group uses a new network namespace, no external NIC, a 1,420-byte inner MTU, one queue and disposable credentials. The historical lab image supplies the WireGuard tools and the LinuxKit host supplies the native driver. The WireGuard-free Node OS release candidate cannot provide the control by itself.

The [script](../../../vpn/bench/run-compare.sh) builds the fixed-profile supervised worker with automatic processing and the comparison image's static OpenSSL 3.0.13. The release build and separate cipher experiments use pinned OpenSSL 3.5.10. The first and third trials start with WireGuard. The second reverses the order.

```sh
# From the node checkout
set -eu
sh vpn/bench/run-compare.sh > raw.csv
python3 -B vpn/bench/compare_report.py < raw.csv > median.csv
python3 -B vpn/bench/compare_html.py < raw.csv > comparison.html
python3 -B vpn/tests/compare_report_test.py
```
