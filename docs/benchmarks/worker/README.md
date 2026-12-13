# FortisWire worker versus kernel WireGuard

13 December 2026 · local ARM64 LinuxKit VM · three trials per case

[Interactive report](comparison.html) · [Raw samples](raw.csv) · [Medians and ranges](median.csv) · [Runner](../../../vpn/bench/run-compare.sh)

See the [repeat comparison](../recheck/README.md) for loopback transfer volume and updated measurements.

The FortisWire executable in this run uses one client process and one server process, one queue each, automatic processing and the comparison toolchain's statically linked OpenSSL. The comparison uses the same historical lab image, network namespace configuration, 1,420-byte MTU and application generator for both implementations. Each run has a fresh namespace. Native WireGuard runs in the VM kernel. Test credentials are disposable. Neither the production image nor an external network participates.

Each row gives medians over three trials. Throughput counts inner IPv4 bytes. CPU is VM busy cores minus sampled background, including both endpoints, generator and kernel. RAM is the change from pre-setup to post-workload container memory, including process overhead and excluding some kernel costs. Within a workload group the process persists across cases. The raw process CPU and RSS columns cover the generator only. Small and paced samples can undercount CPU, so those estimates are omitted below.

| Workload | Implementation | Gb/s | Busy cores | Container Δ MiB | p50 µs | p99 µs |
|---|---|---:|---:|---:|---:|---:|
| rtt · 64 × 1 | wireguard | 0.011 | — | 0.65 | 95.3 | 144.8 |
| rtt · 64 × 1 | fortiswire | 0.013 | — | 6.35 | 74.7 | 111.9 |
| burst · mixed × 64 | wireguard | 0.903 | 2.86 | 0.87 | 298.9 | 555.2 |
| burst · mixed × 64 | fortiswire | 2.424 | 1.60 | 7.23 | 115.5 | 195.0 |
| burst · mixed × 16 | wireguard | 0.591 | 2.18 | 0.78 | 117.3 | 195.3 |
| burst · mixed × 16 | fortiswire | 1.204 | 1.15 | 7.14 | 58.3 | 115.2 |
| burst · 64 × 64 | wireguard | 0.111 | 2.68 | 1.00 | 284.4 | 442.1 |
| burst · 64 × 64 | fortiswire | 0.398 | 1.37 | 6.93 | 85.0 | 121.5 |
| burst · 1400 × 64 | wireguard | 2.205 | 3.01 | 0.87 | 318.2 | 501.0 |
| burst · 1400 × 64 | fortiswire | 4.177 | 1.43 | 6.98 | 171.5 | 243.5 |
| paced · mixed × 16 | wireguard | 0.100 | — | 0.94 | 258.2 | 909.2 |
| paced · mixed × 16 | fortiswire | 0.100 | — | 7.03 | 228.8 | 600.1 |
| trains · mixed × 64 | wireguard | 0.100 | 0.40 | 0.58 | 463.8 | 1141.2 |
| trains · mixed × 64 | fortiswire | 0.100 | 0.16 | 6.74 | 241.8 | 855.2 |

RTT covers two sequential opposite-direction transfers. Other latency samples cover a whole burst and exclude pacing delays. Mixed traffic repeats 64, 128, 256, 512, 1,024 and 1,400 bytes. The paced and train tests target 100 Mb/s. The high-rate workload alternates direction between bursts. See the [generator](../../../vpn/bench/compare.cpp).

FortisWire led the burst throughput cases and consumed more container memory. Two worker processes per local pair incur a fixed cost. Measure process sharing and isolation trade-offs before selecting a deployment model. This comparison cannot isolate the effect of the pool change or resolve the earlier mixed duplex regression. It does not predict host-to-host performance. Repeat on independent servers with a separate generator before using these values for sizing.

Reproduce from the node checkout on a quiet disposable Docker VM with the [lab prerequisites](../../../vpn/README.md).

```sh
sh vpn/bench/run-compare.sh > raw.csv
python3 -B vpn/bench/compare_report.py < raw.csv > median.csv
python3 -B vpn/bench/compare_html.py < raw.csv > comparison.html
```

## Automatic processing versus batching alone

[72 paired observations](paired.csv) · [Median comparisons](paired.md) · [Worker counters](paired-counters.txt)

**The 1% mixed-throughput goal was missed.** Automatic processing fell behind batch-only mode in all four mixed cases. One queue lost 5.24% on alternating bursts and 1.60% on simultaneous duplex. Two queues lost 3.55% and 1.51% respectively. Single-queue alternating burst p99 rose from 143 to 203 µs. At 1,400 bytes automatic mode gained 10.9% throughput on one queue and 1.6% on two queues. Worker CPU per packet fell 27.8% and 20.1% respectively. Use `--batch` for mixed or tail-sensitive trials and retain `--auto` as the lab comparison for uniform bursts.

This is a separate experiment using the [queue workload](../adaptive/README.md), the pinned OpenSSL 3.5.10 package and the same binary for both policies. Its worker SHA-256 was `55f0fad12896905a548b0b754ab04b151ed41636ab5c71bdad7df8fb0e7357c8`, built before freezing OpenSSL timestamp metadata. One and two queues each ran three trials per policy. The [regression check](../../../vpn/bench/guard_mixed.py) validates the full matrix and compares unrounded medians. It exits unsuccessfully on this sample by design. Results include scheduler noise. Repeat with more samples and independent hosts before promoting a policy.

```sh
sh vpn/build-fortiswire.sh build/fw-paired
FW_QUEUE_RUN=adaptive sh vpn/tests/fortiswire.sh build/fw-paired > paired.csv
python3 -B vpn/bench/segment_report.py paired.csv
python3 -B vpn/bench/guard_mixed.py paired.csv
```
