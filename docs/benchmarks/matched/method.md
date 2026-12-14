# Matched Linux VPN benchmark

## What changed

The earlier [TUN experiment](../results.md) let the generator run the Fortis sender and receiver directly. It knew the ready burst length and never waited for a separate endpoint worker. Linux WireGuard did its own work asynchronously. Those rates cannot be used for a head-to-head comparison.

[The new harness](../../../vpn/bench/compare.cpp) uses a single statically linked executable for every case. It sends application UDP through device-bound sockets on lab1 and lab2, checks the received IDs, lengths and duplicates, and rejects delivery timeouts. One group finishes before the next starts. No direct pump calls. Each Fortis endpoint owns a separate thread polling a TUN and a connected UDP socket. It reads up to 32 available packets and transmits without waiting to fill a group. Native WireGuard uses the Linux kernel implementation, a real peer on each interface and the kernel's normal worker scheduling. Each native run requires nonzero encrypted traffic above 1 MB in each direction on both peers. Kernel scheduling and userspace polling are intrinsic differences.

## Controls

- Apple M3 Max host, LinuxKit 6.12.5 ARM64, Docker 27.5.1, eight guest CPUs, guest memory about 7.65 GiB. Same available CPUs 0–7. No per-core pinning, host frequency control or elevated performance-counter access. Only one measured tunnel pair at a time. No external NIC, Internet, routing gateway, NAT or competing test generator.
- [Runner](../../../vpn/bench/run-compare.sh) builds with GCC 13.3, C++20, -O3, static OpenSSL 3.0.13. All endpoints use the same Node OS userspace image, private network namespace, CPU allocation, network settings, IPv4 addresses and 1,420-byte inner MTU. The guest kernel supplies WireGuard 1.0.0. WireGuard tools v1.0.20260223 configure ephemeral local keys. No live infrastructure or installed Node OS kernel was changed.
- WireGuard uses its normal ChaCha20-Poly1305 path. Fortis chacha sends one inner packet per DTLS record, aes128 changes the cipher to AES-128-GCM, balanced uses AES-128-GCM and up to four ready packets per record. This holds the application workload constant. Wire formats, handshakes, packet grouping and worker models differ.
- Three trials with rotating mode order and fresh containers per mode and workload group. The same sequence of sizes, warmup, offered-load algorithm and duration applies to each mode. Closed-loop runs complete different packet counts by design. Setup, key exchange and 192 warm-up cycles are outside timing. Each pair is local and disposable.
- Mixed is a repeating sequence of 64, 128, 256, 512, 1,024 and 1,400 bytes, averaging 564 bytes, including IPv4/UDP headers. Gb/s equals delivered inner bytes × 8 / elapsed seconds / 10⁹. This excludes outer bytes and Ethernet. Each burst changes direction. Traffic is bidirectional over time, never simultaneous full duplex.
- Burst measurements use one window of 16 or 64 in-flight packets, timed for at least 1.5 seconds. This is window-limited throughput, not maximum link capacity. Completion latency includes the whole group. RTT is its own 1.5-second test with two successive 64-byte transfers in opposite directions. The receiving app finishes the first before sending the second. This is an application round trip without WAN delay.
- Paced runs deliver mixed groups of 16 over four seconds at 100 Mb/s. Trains send 24 groups of 4,096 packets, each subdivided into alternating windows of 64. They sleep to the cumulative byte deadline after each train, averaging 100 Mb/s over about 4.44 seconds. Equal mean throughput does not imply equal burstiness. Latency excludes the intentional sleep. Report medians of per-trial metrics, including medians of within-trial quantiles. No pooled percentile claims.
- A pilot combining every size in one session stopped with a receive timeout during the last AES-128 test, near the lab record limit. The exact cause was not isolated. No pilot measurements are included. Separate fresh sessions for the main, size and train groups avoid approaching that limit in the comparison. No change to the session cutoff.

## Accounting limitations

CPU uses the change in guest user, nice, system, IRQ and softirq ticks from [/proc/stat](https://docs.kernel.org/filesystems/proc.html), divided by ticks/s and elapsed seconds. One busy logical CPU is one core-equivalent. Subtract the 750 ms pre-setup guest baseline, then divide by achieved Gb/s for cores per Gb/s. This includes the generator, both endpoints, kernel workers and any unrelated VM work. Process CPU is recorded as a cross-check and misses kernel workers. Tick accounting can undercount periodic activity as described in the [Linux CPU load notes](https://docs.kernel.org/admin-guide/cpu-load.html). In the finely paced runs some guest estimates fell below process time. Do not infer a CPU saving from those samples. Use sustained results and the separately labelled train check, with sampling uncertainty.

RAM is [cgroup v2 memory.current](https://docs.kernel.org/admin-guide/cgroup-v2.html) after the timed workload minus the same fresh container before tunnel setup. The same generator and pre-touched quantile buffer are present in both samples. Includes both endpoints, runtime pages, setup tools, socket memory and kernel allocations charged to that container. Some kernel allocations and shared file pages may be charged elsewhere. This is a point-in-time charged footprint. It cannot isolate marginal per-client cost, peaks or all system RAM. Raw process RSS and VM MemAvailable are diagnostics only. Process RSS excludes kernel WireGuard state and unrelated VM churn makes whole-VM available-memory deltas noisy.

## Reproduce

Run only on a disposable Linux Docker lab with TUN and kernel WireGuard, the two local images identified in the runner, Python 3 and an OpenSSL 3 CLI. The wrapper uses namespace NET_ADMIN and the TUN clone device, with external networking disabled. Run from the node checkout. Do not run groups concurrently.

```sh
sh vpn/bench/run-compare.sh > /tmp/vpn-comparison.csv
python3 vpn/bench/compare_report.py < /tmp/vpn-comparison.csv > /tmp/vpn-summary.csv
python3 -B vpn/tests/compare_report_test.py
```

The saved matrix used two invocations, main plus sizes first, then the train follow-up. The runner also accepts main, sizes or equal for partial runs. Concatenate with a single CSV header before validation. The [validator](../../../vpn/bench/compare_report.py) rejects missing or repeated trials, inconsistent byte totals, incorrect throughput, missed pacing, invalid quantiles and inconsistent CPU ratios.
