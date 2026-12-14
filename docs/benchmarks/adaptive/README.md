# FortisWire automatic processing

[Measured medians](measurements.md) · [72 trials](results.csv) · [18 worker summaries](counters.txt) · [Reproduction](../../FortisWire.md#7-reproduction-and-evidence)

Linux arm64, Docker network isolation, two TUN devices, loopback UDP and statically linked OpenSSL 3.5.10. Both modes used the same worker executable with SHA-256 `edcf7223db9b10db647715cb2ccf574de17d4f62de08f6742878df2e8d7ef9ce`. The [earlier measurement design](../udp-live/README.md) is unchanged except that the candidate now runs automatic processing. Each comparison uses three trials per policy. Trial two reverses policy order. Individual columns are medians. Percentage changes use unrounded medians.

The [harness](../../../vpn/bench/queues.cpp) fixes the queue count for each trial. It warms up for 128 cycles per case and verifies 5,996,544 timed inner packets in total. Each trial traverses mixed, 64, 512 and 1,400-byte bursts, mixed duplex bursts and sparse round trips in that order on the same workers. Consequently the later cases include the effects of earlier GRO activation. Each burst spans 64 packets. Duplex sends 32 each way before draining. Ping-pong measures two sequential deliveries. Times refer to entire cycles. Throughput counts inner IP bytes. Worker CPU and proportional resident memory cover both endpoints and exclude the generator. System-wide CPU and kernel memory are unmeasured.

## Findings

- With one queue, mixed throughput was essentially unchanged at 2.326 versus 2.330 Gbit/s. Burst p99 rose from 145.250 to 176.334 µs. Mixed duplex throughput fell 3.4%, missing the 1% regression goal for that case.
- With two queues, mixed throughput rose 6.6% and mixed duplex throughput fell 0.6%. The two-queue ping-pong CPU cost rose 3.3%.
- At 1,400 bytes, worker CPU time per packet fell 23.7% with one queue and 23.5% with two. Two queues reached 6.422 Gbit/s, with 12.345 MiB worker PSS versus 12.030 MiB for batching alone.
- The automatic workers reported 1,088,415 datagrams grouped and 1,088,067 split, including warmups. GSO and GRO activate independently. Datagrams can arrive individually before GRO is active. The 348 difference is not a loss counter. The harness verified each expected inner delivery. No segmented send fallback or adapter discard was reported.

Three short trials cannot separate scheduler variability from small policy effects. Retain the batch control for latency-sensitive testing. Repeat with an independent traffic source, fixed offered rates, longer samples, reversed case ordering, application latency and per-host resource measurements. Queue replacement, worker loss and lease expiry are separate functional tests outside this timing run. No inference about a physical NIC, peak cloud capacity or relative WireGuard performance follows from these results.
