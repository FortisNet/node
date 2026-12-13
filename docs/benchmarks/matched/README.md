# Fortis v1 versus native WireGuard

**13 December 2026 · ARM64 LinuxKit · one local tunnel pair**

[Interactive comparison](comparison.html) · [Method and reproduction](method.md) · [Trial medians and ranges](summary.csv) · [Raw measurements](raw.csv)

Fortis Balanced led the burst workloads. Native WireGuard used less measured container memory. The benefit was largest with many small packets available at once. Single-packet round-trip tails were similar. Keep WireGuard as the production default until an independent host-to-host run confirms the result and the security review is complete.

## Sustained bursts

Each row uses the same inner IPv4/UDP workload and waits for the entire burst to arrive before starting the next in the opposite direction. Medians of three trials. No unexpected losses, duplicate IDs or incorrect lengths in the completed matrix. Results include both endpoints and the application generator.

| Inner traffic | Window | Native WireGuard Gb/s | Fortis Balanced Gb/s | Ratio | WireGuard burst p99 µs | Fortis burst p99 µs |
|---|---:|---:|---:|---:|---:|---:|
| Mixed | 64 | 0.999 | 2.315 | 2.32× | 465.5 | 142.7 |
| Mixed | 16 | 0.631 | 1.246 | 1.97× | 173.8 | 72.3 |
| 64 bytes | 64 | 0.111 | 0.382 | 3.45× | 444.0 | 106.2 |
| 1,400 bytes | 64 | 2.268 | 3.913 | 1.73× | 462.2 | 203.0 |

The 64-wide mixed trials ranged from 0.689 to 1.017 Gb/s for WireGuard and 2.304 to 2.577 Gb/s for Fortis. With three runs, use the spread to judge repeatability. No inference about physical-line saturation, simultaneous duplex, other CPUs or fleet capacity is warranted.

## What accounts for the difference?

| Mode, mixed 64-wide | Gb/s | Estimated busy cores | Estimated cores/Gb/s | Added container MiB | Burst p50 µs |
|---|---:|---:|---:|---:|---:|
| Kernel WireGuard | 0.999 | 2.85 | 2.86 | 0.89 | 273.5 |
| Fortis ChaCha20-Poly1305, one packet | 1.423 | 1.95 | 1.37 | 3.71 | 203.1 |
| Fortis AES-128-GCM, one packet | 1.714 | 1.99 | 1.16 | 3.54 | 166.8 |
| Fortis Balanced, AES-128-GCM, up to four | 2.315 | 1.93 | 0.84 | 3.93 | 123.2 |

Even with the same AEAD family and a single packet per record, the Fortis path delivered 1.42× the native rate in this VM. Different scheduling, framing and crypto implementations prevent attributing that result to one component. Within Fortis, changing the cipher raised median mixed throughput by about 20%. Adding opportunistic grouping raised it by another 35%. The 1,400-byte packets cannot share a record. At that size grouping made little difference.

The estimated CPU cost per delivered Gb/s fell by about 71% in the 64-wide mixed workload. This is a guest tick estimate. It is sensitive to host scheduling and includes generator work. The matched memory delta went in the opposite direction, about 3.05 MiB more for the Fortis pair. This includes the incremental crypto runtime, worker stacks and container-charged kernel memory. Some kernel memory can fall outside the cgroup. It is not a per-client RAM comparison. VM-wide available memory varied by more than the estimated signal.

## Latency

For a single 64-byte request and return, median RTT was 94.6 µs for WireGuard and 69.5 µs for Balanced. The within-trial p99 medians were 114.459 and 114.416 µs. The difference is too small to call a tail-latency win. With evenly paced 16-packet groups at 100 Mb/s, p99 group completion was 710 versus 457 µs. The 100 Mb/s evenly spaced CPU counters were inconsistent with process time and are excluded from conclusions.

## CPU at equal delivered load

To check the tick discrepancy we ran 24 longer trains at a matched average of 99.86 Mb/s, 98,304 mixed packets per trial, one 64-packet window at a time. This changes the traffic pattern, so it does not resolve the CPU cost of uniformly spaced packets.

| Mode | Guest busy cores less baseline, median (range) | Process cores, median | Container MiB above baseline |
|---|---:|---:|---:|
| Native WireGuard | 0.432 (0.412–0.439) | 0.122 | 0.61 |
| Fortis Balanced | 0.178 (0.171–0.189) | 0.182 | 3.84 |

Process-only timing misses the native kernel workers and would reverse the ranking. The longer trains brought the Fortis guest estimate close to process time, though still slightly below it. Treat the guest figures as directional. No exact CPU savings percentage is supported for uniformly paced traffic.

## Next decision

Before switching a real server, repeat with endpoints on separate hosts, independent traffic generators and IRQ-aware profiling. Compare resident memory versus the number of active peers on a shared interface. Use actual deployment MTUs and link rates, then test loss, latency, many flows and idle wakeups. The present comparison does not establish production readiness or equal security properties.
