For the single-packet worker used by the Flutter test path, see [point memory, latency and cipher results](memory.md).

# Supervised worker regression check, 13 December 2026

[All 72 observations](paired.csv) · [Medians including CPU, PSS and latency](paired.md) · [Grouping counters](counters.txt)

The Linux ARM64 package added a second application protocol. This check measures the **existing supervised worker** after that change. It gives no throughput estimate for the separate single-packet point link or for a physical network. Both modes used the same executable, loopback UDP, TUN, 64 flows and three trials per configuration. The middle trial reversed mode order. Worker SHA-256 is recorded in [worker.sha256](worker.sha256).

| Queues | Mixed batch → automatic, Gbit/s | Mixed duplex batch → automatic, Gbit/s |
|---:|---:|---:|
| 1 | 2.354 → 2.349 (−0.2%) | 1.807 → 1.818 (+0.6%) |
| 2 | 3.089 → 3.140 (+1.7%) | 2.343 → 2.333 (−0.4%) |

All four medians meet the existing 1% regression budget on this run. The [prior build](../shared/README.md#mixed-traffic-qualification) missed one case by 0.02 percentage points. Differences this small on a shared machine do not establish a reliable speedup. Retain batch-only as a control and repeat with independent hosts before release.

Reproduce from the Node checkout with a fresh [package](../../deployment/fortiswire.md).

```sh
FW_QUEUE_RUN=adaptive sh vpn/tests/fortiswire.sh build/fortiswire-v1 > paired.csv 2> paired.log
python3 -B vpn/bench/segment_report.py paired.csv
python3 -B vpn/bench/guard_mixed.py paired.csv
```
