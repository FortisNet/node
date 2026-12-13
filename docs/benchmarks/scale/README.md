# How much memory does a connected Fortis peer add?

[Median results](summary.md) · [All 18 trials](scale.csv) · [Harness](../../../vpn/bench/scale.cpp) · [Session policy](../../../vpn/include/session.hpp)

## Reproduction

From the node checkout with Docker, a local builder image, Python 3 and OpenSSL 3 CLI installed, run the following. The first command retrieves the pinned source if missing. The runner verifies its checksum again, builds Linux static libraries, checks mutual authentication and worker behaviour and generates disposable credentials. It needs cgroup v2 accounting, glibc with mallinfo2, over 20,000 available local UDP ports and several GiB of free RAM.

```sh
sh scripts/fetch-openssl.sh
sh vpn/bench/run-scale.sh /tmp/new-scale-results
python3 -B vpn/bench/test_scale_report.py
```

## What the workload measures

LinuxKit 6.12.5 ARM64, Docker, GCC 13.3 -O3, OpenSSL 3.5.10, one network-isolated container with all capabilities dropped. Three fresh process pairs per size and mode, alternating mode order. Each process has one worker, one credential context, one reusable packet pool and one connected UDP socket per peer. The client generator and server share a VM. Each peer completes its own mutually authenticated DTLS 1.2 handshake with AES-128-GCM. Test identities are reused across peers. Admission is sequential. Setup includes port exchange and worker registration.

The library control uses the original OpenSSL buffer settings. Compact limits the send fragment to 1,500 bytes and asks OpenSSL to free drained buffers once after successful authentication. Reads still have space for a full 16 KiB plaintext. The limit exceeds the lab's 1,435-byte record cap. No negotiated fragment extension was added. Older OpenSSL builds below 3.5 use the send cap alone. Compare modes within the same library build only.

After one discarded handshake the server samples a warm baseline. Idle means all sessions have been admitted before application traffic. Active is a snapshot immediately after every peer has exchanged data. Neither sample measures a peak or prolonged inactivity. RSS comes from smaps_rollup. Heap is glibc uordblks plus hblkhd, including allocator effects and pages that may never become resident. These measures overlap. Each delta includes the socket wrappers, handle array and worker slots. The kernel column uses cgroup memory.stat for the whole container including both processes, slab and unrelated cache fluctuations. Negative deltas can occur. It cannot isolate server socket allocations.

One warm sweep precedes 16 timed sweeps. Each sweep pipelines one 256-byte synthetic IPv4 packet per peer and one response, in fixed order. The receiver checks the peer and round on every delivery. Throughput counts inner bytes in both directions and includes the final synchronisation. CPU measures the server process only, including its system time. A separate sequential server-initiated echo phase samples at least 1,000 unloaded RTTs per trial. Latency columns are medians of trial percentiles.

This is a worker and transport test. It excludes TUN, NAT, physical links, independent client machines, packet loss, churn and real traffic scheduling. The [native WireGuard comparison](../matched/README.md) uses another workload and library build. Its rates cannot be compared directly to these results.

## Interpretation

At 10,000 peers, compact mode saved 106.9 MiB of idle server RSS (12.4%) and 55.8 MiB after traffic (6.5%). All three paired trials show the memory saving. Some buffers are allocated again when traffic starts. Retain the compact policy in the lab and the library control for repeat measurements.

At the same count, median server CPU cost fell from 1.916 to 1.810 µs per inner packet while CPU occupancy rose from 0.785 to 0.810 cores. Throughput ranged from 0.821 to 0.887 Gbit/s with library defaults and 0.837 to 0.930 Gbit/s in compact mode. The ranges overlap. One compact trial had a 22.416 µs p99, higher than every control trial. Three runs on a shared VM cannot establish a reliable latency or throughput advantage. Repeat at fixed offered load on dedicated hosts.
