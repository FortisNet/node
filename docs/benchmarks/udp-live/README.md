# FortisWire encrypted UDP segmentation

Keep `--segments` optional. Use `--batch` for mixed traffic in the lab. For sustained bursts of equal-sized packets, try one segmented queue first for efficiency. A second queue increased throughput at a higher CPU and memory cost. The executable default is unchanged.

[All medians](measurements.md) · [72 raw trials](results.csv) · [Worker counters](counters.txt) · [Datagram adapter](../../../vpn/include/segmented_io.hpp) · [Test cases](../../../vpn/tests/segmented.cpp)

## Results

With one queue and 1,400-byte packets, median throughput rose from 3.888 to 4.282 Gbit/s, CPU fell from 4.390 to 3.183 µs per packet and burst p99 fell from 205.625 to 199.709 µs. Combined worker PSS increased from 8.738 to 8.920 MiB. With two queues throughput reached 6.307 Gbit/s at 3.812 µs per packet and 12.382 MiB PSS.

For mixed bursts, throughput fell 1.1% with one queue and 1.7% with two. Two-queue burst p99 rose from 112.000 to 118.459 µs. The mixed pattern cycles through six lengths, limiting opportunities to group adjacent records. Three trials cannot establish the significance of small differences. Sparse round trips do not exercise grouping.

## Scope and controls

The same Linux arm64 package ran both modes in a network-isolated Docker VM with two TUN devices, connected loopback sockets and one authenticated process pair per queue. OpenSSL 3.5.10 was linked statically. Executable SHA-256 was `5bc8fd8747564baf79df57ef135ab41fcab49462def39a68ea0977244d493496`. Both modes used adaptive processing and unpinned workers. Trial two reversed mode order. These short, closed-loop measurements do not establish NIC performance, sustainable throughput at a fixed offered load, or a comparison with native WireGuard.

The [generator](../../../vpn/bench/queues.cpp) warmed up for 128 cycles per case. It checked sequence, length, address, port, direction and duplicate delivery across 5,996,544 timed inner packets. Each burst case used 1,536 cycles of 64 packets across 64 flows alternating direction, or 32 flows each way with both directions outstanding. Mixed sizes were 64, 128, 256, 512, 1,024 and 1,400 bytes. Ping-pong used 4,096 sequential request/response cycles. Throughput counts inner IP bytes. Latencies measure whole cycles. CPU sums both sides' process clocks and PSS sums proportional resident memory after each case. These exclude the generator and do not account for all kernel resources.

The adapter collects adjacent equal-length ciphertext datagrams from one authenticated session during a bounded transmit turn. It restores datagram boundaries before DTLS processing. Across 18 segmented workers including warmups, 1,091,471 datagrams were grouped and the same count split, with zero reported fallbacks or discards. These counters span all cases. A separate forced rejection test verified individual delivery and a simulated partial send stopped the batch without retry. Per-worker buffers reserve about 110 KiB when selected. Avoid allocating them across idle sessions.

Before wider use, measure on independent hosts with actual NICs, matched offered load, loss, reordering, MTU changes and one-sided offload support. Check lease renewal and worker failure across queues.

## Reproduction

From node, use the [disposable lab prerequisites](../../deployment/fortiswire.md) and the pinned OpenSSL archive.

```sh
set -eu
out=$(mktemp -d)
sh vpn/build-fortiswire.sh "$out/package"
FW_BATCH_TEST=segments sh vpn/tests/fortiswire.sh "$out/package"
FW_QUEUE_RUN=segments sh vpn/tests/fortiswire.sh "$out/package" > "$out/results.csv" 2> "$out/run.log"
grep '^segments grouped=' "$out/run.log" > "$out/counters.txt"
python3 -B vpn/bench/segment_report.py "$out/results.csv" > "$out/measurements.md"
python3 -B -m unittest discover -s vpn/bench -p 'test_*.py'
sh vpn/lab.sh test
sh vpn/lab.sh asan
```
