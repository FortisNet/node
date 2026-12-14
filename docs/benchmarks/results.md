# VPN prototype results • 13 December 2026

> Historical prototype. For the current branches, see the [FortisWire comparison](recheck/README.md) and [deployment status](../FortisWire.md#8-release-boundary).

## Decision at the time of this experiment

Keep native WireGuard in service. Continue testing opportunistic grouping of already queued small packets. Use single-packet delivery for sparse traffic. Both ends of the experimental path run on one host. No throughput figure here represents Internet service capacity.

The final [raw results](final/) were rerun at b66e043 with worker-local credentials. Run [report.py](../../vpn/bench/report.py) over that directory to obtain medians of three trials for each mode and size. The [baseline](baseline.md) records hardware, software and caveats. Old measurements in the parent directory remain available, including an earlier shared-context run. The original crypto, batch, transport and TUN code entered at 1aaa152, 4a3499c, 85a6dad and 3ff66d0. Initial privacy and expanded TUN runs used e32fd36 and 48605b4 respectively.

## Application to application

Two IPv4 TUNs, one Linux namespace and one synchronous pump. Synthetic inner UDP packets cycle through 64, 128, 256, 512, 1,024 and 1,400 bytes **including** IP/UDP. Each trial alternates the transfer direction every burst, primes 512 packets and checks 6,144 packet IDs and sizes. Results below are medians with 16 ready packets. p99 covers the entire burst, including delivery, in microseconds. CPU is process seconds per wall second per Gb/s. Outer bytes are modelled IPv4 including UDP and record overhead. No Ethernet, retransmission or setup bytes are included. RSS and p50/p95/p99.9 are in the [CSV](final/tun.csv).

| Variant | Inner Gb/s | kpps | CPU cores per Gb/s | Burst p99 µs | Extra bytes per 100 inner bytes |
|---|---:|---:|---:|---:|---:|
| A • raw TUN relay | 3.945 | 874 | 0.253 | 18.88 | 0 |
| D • framed UDP control | 2.695 | 597 | 0.371 | 27.46 | 6.03 |
| E • ChaCha20-Poly1305 | 1.238 | 274 | 0.808 | 62.08 | 11.17 |
| F • AES-128-GCM | 1.537 | 341 | 0.651 | 49.00 | 12.59 |
| G • AES-256-GCM | 1.549 | 343 | 0.646 | 47.92 | 12.59 |
| I • AES-128-GCM, up to four ready packets | 2.083 | 462 | 0.480 | 36.96 | 6.73 |

I versus F improved rate by 35.5% and reduced CPU per Gb/s by 26.2%. At 64 bytes the corresponding rates were 0.338 and 0.191 Gb/s. At 1,400 bytes they were 3.445 and 3.402 Gb/s. With just one mixed packet ready the rates were 1.481 and 1.484 Gb/s, both with 3.375 µs p99. The small AES-128 versus AES-256 difference across runs does not justify a universal winner. The CPU and throughput changes fall short of the requested first targets of 30% and 1.5× in this comparison. A lost four-member record discards all four. There is no aggregation timer.

A and D are offline controls in a separate executable. A measures two TUNs and application I/O, excluding router/NAT processing. B, [kernel WireGuard](kernel.csv), measured 0.098 and 0.584 Gb/s for single and 16-packet bursts. Its scheduling, kernel worker cost, wakeups and topology are different. Do not divide these rates into the synchronous pump results to infer a protocol advantage. C, tuned native WireGuard, requires staging. Changing the application's burst size is not kernel tuning.

## Component experiments

- H • [mmsg](final/batch.csv) achieved 2.96 Mpps at width 32 versus 1.94 Mpps for [ordinary UDP](final/baseline.csv). With one descriptor, mmsg fell to 1.22 Mpps. All are single-thread local I/O. Vectorised transport and multi-buffer cryptography remain independent experiments.
- [AEAD seal and open](final/crypto.csv) measured 2.48, 2.39 and 0.95 million mixed operations/s for AES-128, AES-256 and ChaCha respectively. Per-record overhead is substantial even with an accelerated primitive. These tests exclude network I/O.
- J • [session memory](final/memory.csv) includes nominal empty slot size and process RSS deltas across 1–100,000 slots. Up to 1,000 pairs established with distinct sockets. At 1,000 the RSS delta was about 105 MiB for both sides, with shared issuer/credential contexts per role on one thread. A 32-slot pool occupies 48,000 buffer bytes per worker, descriptors are four bytes. The transport also allocates internal buffers. No zero-copy claim. A release-buffer trial did not improve memory. No like-for-like native RAM result.
- K • [encrypted loopback](final/tunnel.csv) with 1, 2, 4 and 8 worker-owned pairs delivered 4.95, 8.89, 16.48 and 31.80 Gb/s respectively. Each primes 1,024 packets and delivers 24,576 timed packets. Includes record framing, validation, UDP, DTLS and a final sample merge. Excludes TUN, tenant scheduling, WAN, NAT and physical NICs. Timing quantiles are per record. These are aggregate inner bytes across workers. No core pinning or demonstrated NUMA locality.
- L • kernel bypass deferred until an external test identifies a driver/queue bottleneck. M • accelerated ESP remains a staged comparison. Additional interfaces carry integration, review and operational costs. None of A–M here establishes commercial readiness.

## Reliability and economics

Timed lab paths fail on unexpected delivery errors. [Stress evidence](stress.txt) includes four-worker churn and intentional loss every 31st record starting at zero. 81,920,000 writes across 80,000 sessions, 2,720,000 deliberate record drops, remaining records checked. Duration 54.5 seconds. A multi-day soak, real link jitter, malicious load, device suspension and real WAN handover remain open.

No external download/upload rates, simultaneous full duplex, hardware cycles, IPC, energy, NIC saturation or deployment prices were observed. Alternating directions does not measure simultaneous throughput. Never use the table to size a fleet. For staging, define usable capacity as the minimum of sustainable ingress, egress, upstream and CPU-limited throughput after reserves and redundancy. Cap active users by the smaller of usable capacity divided by busy-hour demand per user and available RAM divided by measured active-peer cost, with idle peers, queues and NAT accounted separately. Measure watts above idle divided by useful Gb/s for joules/Gb. Divide fully loaded monthly cost by usable Gb/s or supported active users. Report distributions and verify the failover peak. Inputs are currently unknown.

## Confirmation after adding the stream adapter

[Revision 209180a](209180a/) repeats the UDP, cipher, worker, memory, privacy and TUN experiments after adding transport selection and compacting the slot metadata. Same settings. In [the TUN run](209180a/tun.csv), 16 ready mixed packets reached 1.531 Gb/s singly and 2.079 Gb/s grouped. That is +35.8%. Process cores/Gb/s fell from 0.6533 to 0.4811 (−26.4%). Burst p99 fell from 48.63 to 37.13 µs. At 1,400 bytes the values were 3.367 and 3.366 Gb/s. Slot size is now 40 bytes. The 1,000-pair RSS delta remained 110,231,552 bytes. TLS 1.3 stream correctness was tested separately. No stream performance claim is made.
