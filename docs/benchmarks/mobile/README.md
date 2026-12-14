# Point worker and Android lab measurements

13 December 2026 · Linux ARM64 on Docker Desktop · development builds

## Bounded packet draining

Run `sh vpn/point/compare-drain.sh NEW_DIRECTORY` from Node. The [harness](../../../vpn/point/memory_check.py) uses two pinned DTLS point workers, loopback UDP and Unix datagram adapters. The baseline is Node `17db2fc`. Both versions use the same toolchain image and its OpenSSL. Each row below is a median of six trials per build in alternating order. After 200 warmup iterations, the duplex case exchanges 10,000 packet pairs. The burst case completes 2,500 groups of eight one-way packets. Payloads vary from 28 to 1,420 bytes including headers. Every received datagram is compared with its input. Latencies cover a whole pair or whole burst. CPU covers both child processes including setup and warmup.

| Trial | Median µs before → after | p99 µs before → after | Worker CPU ms before → after |
|---|---:|---:|---:|
| [Burst](burst.csv) | 63.93 → 61.27 | 92.15 → 89.35 | 136.44 → 131.21 |
| [Burst repeat](burst-repeat.csv) | 64.48 → 61.40 | 91.96 → 91.50 | 138.59 → 131.42 |
| [Duplex](duplex.csv) | 46.91 → 46.71 | 70.96 → 70.58 | 277.81 → 274.60 |
| [Duplex repeat](duplex-repeat.csv) | 48.02 → 47.85 | 71.00 → 69.81 | 280.38 → 281.65 |

Median burst latency fell 4.2–4.8% and worker CPU fell 3.8–5.2%. Duplex CPU varied from a 1.2% reduction to a 0.5% increase. Median resident stack remained 28 KiB per worker. This metric excludes heap and shared libraries. The test measures this revision as a whole, including control checks. It cannot establish internet throughput, phone battery life or superiority to WireGuard. The emulator was also running on the host. Repeat on dedicated hardware before setting a performance budget.

## Local Android gateway

A [60-second sample](gateway.csv) during the ChaCha20-Poly1305 emulator run recorded 235,821 µs of gateway container CPU over 60.01 seconds, about 0.39% of one core. Memory snapshots were 9.18 and 9.55 MiB. The TUN recorded no additional drops or errors. The workload included uncontrolled background traffic and a rate-limited emulator. These values are neither idle baselines nor capacity estimates. The cgroup includes helpers and excludes the Android app and host relay.

The local server and Mac share outbound connectivity. Evidence for forwarding combines the independent Android UID's VPN, DNS and HTTPS checks, gateway packet counters, and loss of connectivity while the slot was suspended. This local test cannot demonstrate a geographically different exit IP.

On 13 December 2026, the Android 15 ARM64 emulator reported AES-128-GCM with the default server and ChaCha20-Poly1305 with the forced fallback lab build. Both passed HTTPS, timed out during slot suspension and recovered on the same Android TUN after restoration. The AES fixture also permitted public TCP 80 during the initial run. The final emulator rules allow TCP 443 and selected DNS only.

With ChaCha20-Poly1305, five successive independent probes passed before the scheduled 210-second refresh. The gateway recorded a second authenticated association. A fresh independent HTTPS check passed on the original Android interface (index 18). Explicit disconnect and a new connection with the final rebuilt APK produced index 19 and another successful check. No long-lived TCP transfer crossed the refresh in this experiment. The test demonstrates fresh authentication and recovery, with no guarantee of uninterrupted streams.
