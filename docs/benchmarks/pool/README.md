# Fixed worker regression check, 13 December 2026

This check measures the separate supervised Linux ARM64 worker over loopback TUN. The worker uses its original fixed routes. The two-client integration test measures correctness and isolation. These timings cannot establish the throughput of the new pooled server.

Each run has 72 observations. Each case compares three batch-only trials with three automatic trials from the same executable. Mode order reverses on the middle trial. See the [reproduction commands](../point/README.md).

| Automatic throughput relative to batch | One queue mixed | One queue duplex | Two queues mixed | Two queues duplex |
|---|---:|---:|---:|---:|
| Initial build | −0.1% | −1.64% | −1.23% | −0.5% |
| Fixed worker build | +0.5% | −0.2% | +0.9% | −0.3% |

* [Initial measurements](paired.csv), [medians](paired.md), [counters](paired-counters.txt). Worker SHA-256 `783a504781d68892b9d53f9fedc5fb68f5052373d676e9067ae49ad32414e266`. This build included the new application protocol selector in the fixed worker and missed the 1% limit twice.
* [Retained measurements](fixed.csv), [medians](fixed.md), [counters](fixed-counters.txt). The Makefile restricts pool negotiation to the executables that implement it. The [worker hash](worker.sha256) matches the [earlier build](../point/README.md). All four comparisons meet the unchanged limit. For 1,400-byte packets the worker used 27.4% less CPU per packet with one queue and 23.4% less with two. Two-queue p99 increased from 137.917 to 148.375 µs for those packets.

The selector runs at handshake. These short runs on a shared host do not identify the cause of the timing variation. Keep the first run for comparison and repeat on dedicated hosts before making deployment decisions.
