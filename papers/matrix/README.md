# FortisWire component and capacity tests

These Linux loopback measurements supplement the original benchmark. Do not merge the samples. The new run changes process lifetime, run order and the number of sizes. The size and session sweeps require experimental AEGIS-128L. The four-treatment follow-up also uses DTLS AES-128-GCM. The registry timing has no data channel.

## Reproduce

Start in the Node repository. Use an idle, disposable ARM64 Docker VM with cgroup v2, TUN and kernel WireGuard. The host needs Python 3, Git, OpenSSL, Docker and a POSIX shell. The runner extracts Node revision 3c6df6e3ea6bc28f76af4a1ec0c22fe0cfa335fa into a temporary directory. It leaves the checkout untouched. Run each test sequentially. The packet test grants NET_ADMIN and TUN access only in the isolated container. Do not point these scripts at a production gateway.

```sh
set -eu
out=$(mktemp -d)
docker build -t fortiswire-compare:local - < vpn/bench/Dockerfile.compare
git clone --depth 1 --branch 0.9.1 https://github.com/aegis-aead/libaegis.git "$out/src"
export FW_AEGIS_SOURCE="$out/src"
sh papers/matrix/run.sh >"$out/results.csv"
sh papers/matrix/clients.sh >"$out/clients.csv"
sh papers/matrix/registry.sh >"$out/registry.csv"
sh papers/matrix/factorial.sh >"$out/factorial.csv"
echo "$out"
```

The recorded comparison image ID was `sha256:e197a1377e40f657e652ea1afe7757919387cc4878900b162f56aaef60cc13b5`. OS package repositories can change. All tests use Docker's isolated network and disposable keys. No real user accounts, production signing keys or external routes are involved.

## Validate the archived tables

```sh
python3 -B papers/matrix/report.py | diff -u papers/matrix/tables.tex -
python3 -B papers/matrix/factors.py | diff -u papers/matrix/factors.tex -
```

- [Packet sizes](results.csv) use 64-packet bursts. The only worker source change in the single-record control replaces the balanced policy with the single-member policy. The drain algorithm stays enabled. Zero denotes the deterministic mix. Every size starts a fresh tunnel. The script checks the kernel transfer counters for WireGuard. The report checks size, duration, rate, CPU accounting, quantiles, coverage and reconstructed record count.
- [Session scale](clients.csv) uses the scale harness with mandatory AEGIS and compact buffers. The server and generator run as separate processes in one container. Each run reserves slots, then measures idle and post-traffic RSS. The first tenth or all sessions exchange traffic. The Linux RSS readings come from smaps_rollup. The musl build omits glibc heap statistics. The functional test verifies peer index, round, delivery and sent counts. Synthetic sessions share test credentials per role.
- [Registry](registry.csv) measures sequential grant commands in an isolated container. Distinct public certificates are prepared before timing. Work includes launching the management process per grant, checking trust and duplicates and synchronously publishing the files. Each trial starts with a fresh state directory. Slot and pin counts must match. Container filesystem timing depends on the backing store.

To analyse a fresh run, copy report.py and the new CSV files into a sibling directory of matrix under papers and run that copy. Keep the archived measurements intact.

## Four-treatment follow-up

[Run order and build](factorial.sh) · [16 observations](factorial.csv) · [Validation and paired analysis](factors.py)

This experiment measures the interaction between record policy and the complete data path. Four ordered blocks each contain all four treatments once. Each treatment follows each other treatment exactly once within blocks. Slots A and B use DTLS AES-128-GCM with limits one and four. C and D use direct AEGIS-128L at the same limits. The order is ABDC, BCAD, CDBA, DACB. Every trial starts a fresh isolated process pair and discards 192 warm-up cycles. Both roles assert the expected negotiated suite and data suite before admission.

In the temporary worker exports the local offload eligibility flag is false for both paths. DTLS still uses the ordinary OpenSSL datagram BIO. The direct worker still uses socket I/O. The validator infers record counts from 69 and 53 fixed bytes respectively, plus two bytes per member. It rejects non-integral counts, impossible occupancy, order changes, rate discrepancies and invalid timing statistics. The statistical unit is the four-treatment block. The four observations per cell share a host and are unsuitable for general population claims.

## Implementation audit

| Item | Evidence and scope |
|---|---|
| 6. VPP | [Bounded pipeline](../../vpn/src/fortiswire.cpp) with a fixed sequence of operations. No VPP graph engine or async IPsec backend. |
| 7. Tailscale | [DTLS socket filter](../../vpn/include/segmented_io.hpp) supports UDP segmentation and coalescing. Direct AEGIS bypasses it. TUN segmentation was absent from the comparison. |
| 8. Other runtimes | [OpenSSL DTLS](../../vpn/include/session.hpp) authenticates sessions. The measured worker uses Linux TUN and UDP. DPDK, AF_XDP, Seastar, Noise and Intel Multi-Buffer are external comparisons. |
| 17. Sizes | [63 observations](results.csv) across six lengths and a synthetic mix. Captured application workloads remain open. |
| 18. Clients | [18 worker trials](clients.csv) and [12 registration trials](registry.csv). Long-idle, simultaneous login and mixed customer workloads remain open. |
| 25–27. Format, grouping and padding | [Record codec](../../vpn/fortiswire/include/fortiswire/record.hpp) supports bounded groups and optional buckets. Test arms use zero padding. The mobile exit carries one packet per record. |
| 28. MTU | [DTLS size cap](../../vpn/include/session.hpp) and validation exist. Dynamic path probing and black-hole recovery need qualification. |
| 29. Multi-buffer | [Direct record encryption](../../vpn/include/aegis_lab.hpp) handles one job per call. Cross-record SIMD scheduling remains open. |
| 30. Amdahl | [Section 17](../experiments.tex) gives the acceleration bound. The cipher time fraction needs profiling. |
| 31–32. Handshake and resumption | [Mutual DTLS](../../vpn/include/session.hpp) with ALPN, cache and tickets disabled. The AEGIS test rejects resumed sessions. Handovers establish fresh associations. |
| 33. Rotation | [Lifetime and write budget](../../vpn/include/session.hpp) plus [early refresh](../../vpn/include/point_state.hpp). Byte ceiling follows from record bounds. No separate measured optimal byte threshold. |
| 34. Replay | [AEGIS replay bitmap](../../vpn/include/aegis_lab.hpp) under serial ownership. Sharing one receive epoch across concurrent writers would require synchronisation. |
| 35–36. Vector processing and adaptation | [Drain feedback](../../vpn/fortiswire/include/fortiswire/packet.hpp) and [traffic shape](../../vpn/fortiswire/include/fortiswire/adaptive.hpp) adjust work per turn. Neither direct latency feedback nor a general packet graph is implemented here. |
| 37. Memory | [Worker slots](../../vpn/fortiswire/include/fortiswire/worker.hpp) and reusable pools avoid a permanent full packet array per inactive peer. Live sockets and crypto contexts still cost memory. |
| 38. NUMA | [Queue experiments](../../docs/benchmarks/queues/README.md) include CPU pinning. NUMA allocation and NIC affinity remain unverified. |

Initial fixture checks correctly rejected a fixed AES handshake policy in the strict AEGIS trial and a registry address reserved for inner traffic. The successful runs use the same hardware policy as the supervised worker and a separate documentation address for registry configuration. Neither failed setup generated timing samples.

## Kernel integration experiment

The two experiments below answer different questions. The LinuxKit comparison uses the full burst worker. The guest isolates one client using a single packet per record. The original paper's historical trials remain unchanged.

### How much work crosses TUN?

[42 ARM64 LinuxKit 6.12.5 observations](offload-arm.csv) and [21 paired worker samples](offload-io.csv) cover seven workloads, two implementations and three trials. For mixed bursts of 64 packets, the medians were

| Path | Gbit/s | Estimated busy cores | Burst p99, µs | Cgroup growth, MiB |
|---|---:|---:|---:|---:|
| Userspace FortisWire | 2.550 | 1.560 | 145.54 | 9.43 |
| Native WireGuard | 0.979 | 2.806 | 461.33 | 1.02 |

FortisWire delivered 2.60 times the throughput and used more memory. Cgroup growth is a change during a trial, not total resident memory. The two workers together recorded 111.76 context switches per 1,000 packets at the median. Linux process I/O counters showed one byte read and one written per delivered inner byte. These counters cannot measure physical copies or account for every socket call. Hardware cycle access was denied, represented by −1. We excluded an earlier run that overlapped compilation and produced invalid CPU estimates.

On an idle ARM64 development VM with TUN and native WireGuard, from node, set FW_AEGIS_SOURCE to a clean libaegis checkout at fb173f3ea32e16c1c93c43035804ba6daf3adc59.

```sh
docker build -t fortiswire-compare:local - <vpn/bench/Dockerfile.compare
export BUILDER=fortiswire-compare:local NODE_OS=fortiswire-compare:local
FW_WORKER_PROFILE=1 sh vpn/bench/run-compare.sh >repeat.csv 2>repeat.log
python3 vpn/bench/compare_report.py <repeat.csv
grep '^workers,' repeat.log | cut -d, -f2-
```

### Does moving one endpoint into the kernel reduce round-trip time?

The [Node OS fixture](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/tools/fortiswire/kernel-lab) uses Linux 6.18.66-fortis under QEMU x86-64 software emulation on ARM64. Run it with both repositories on experiment/fortiswire-kernel. The [diagnostic peer](../../vpn/tests/kernel_guest.hpp) uses the same executable, inner UDP socket pattern, AEGIS-128L profile and userspace responder in both arms. One arm runs a TUN adapter in a thread. The other hands a fresh session to fwlab0. The timer includes sending, peer processing and checking the reply. There is no NIC or internet path.

| Inner IP bytes | TUN p50 / p99, µs | Kernel p50 / p99, µs | p50 reduction |
|---:|---:|---:|---:|
| 64 | 235.23 / 454.50 | 166.27 / 339.15 | 29.3% |
| 1,400 | 289.88 / 468.44 | 221.02 / 397.48 | 23.8% |

[Guest observations](offload-guest.csv) are in boot order, with times in nanoseconds. For each size and arm, discard 32 warm-ups, sort 512 synchronous exchanges and select zero-based indices 255 and 505. Report the median across four boots for each statistic and calculate 100 × (1 − kernel/TUN) on p50. Every pair improved at p50. The 1,400-byte p99 increased on boot two. Emulation, the small sample and the simplified adapter limit generalisation. No native kernel throughput, CPU or memory gain follows from these figures.

Run `python3 -B papers/matrix/offload.py` to validate both saved datasets. The ARM64 comparison below extends this study. Native x86-64 trials, real Flutter traffic and independent kernel review remain release gates.

## Native ARM64 three-way comparison

On 15 December 2026 the Apple M3 Max ran 36 disposable Linux 6.18.66 guests through Apple's Virtualization framework, one boot per treatment, workload and repetition. The ARM64 CPU executed the guest instructions directly. Each VM used four vCPUs, 1 GiB of memory, the same initramfs and no external NIC. The research kernel builds in TUN, WireGuard with architecture-specific ChaCha and Poly1305, and FortisWire with ARM AES instructions. Neither the container LinuxKit kernel nor the release x86-64 Node OS image ran this workload.

On ARM64 Linux loopback, **kernel FortisWire delivered up to 39.5% higher burst throughput and approximately 45% lower median round-trip latency** than standalone FortisWire. The largest throughput gain came from 1,400-byte packets. The latency test sent one 64-byte packet out and one back.

| Median of three boots | Kernel FortisWire | Standalone FortisWire | Linux WireGuard | Kernel vs standalone FortisWire |
|---|---:|---:|---:|---:|
| Mixed bursts, Gbit/s | 3.018 | 2.497 | 1.624 | +20.9% |
| 64-byte bursts, Gbit/s | 0.372 | 0.348 | 0.182 | +6.8% |
| 1,400-byte bursts, Gbit/s | 6.092 | 4.368 | 3.881 | +39.5% |
| Mixed bursts, busy cores | 1.53 | 1.95 | 2.45 | -21.8% |
| Mixed bursts, cores per Gbit/s | 0.505 | 0.778 | 1.507 | -35.1% |
| 64-byte round trip, median µs | 39.46 | 71.58 | 70.38 | -44.9% |
| 64-byte round trip, p99 µs | 60.67 | 109.58 | 107.54 | -44.6% |
| Mixed bursts, p99 µs | 122.75 | 202.33 | 331.92 | -39.3% |
| 64-byte bursts, p99 µs | 131.29 | 113.42 | 362.00 | +15.8% |
| Mixed bursts, available RAM decrease, MiB | 12.08 | 5.85 | 3.69 | +106.6% |

The last column uses unrounded medians. On mixed traffic the kernel moved **20.9% more data per second with 21.8% fewer busy cores**. It avoids copying packets through the app’s TUN interface. Packet grouping also differs, so the test measures both changes together.

Two trade-offs matter. Guest available RAM fell by an extra 6.23 MiB during mixed bursts. For 64-byte bursts, the time to finish 99% of bursts (p99) rose by 15.8%.

Against Linux WireGuard, kernel FortisWire delivered 85.9% more mixed throughput with 37.6% fewer estimated busy cores. Median 64-byte round-trip time fell 43.9%.

Each trial ran 192 warm-ups and then at least 1.5 seconds. Bursts alternate direction after delivery of 64 datagrams. Mixed inner IP lengths cycle through 64, 128, 256, 512, 1,024 and 1,400 bytes. RTT sends a single 64-byte packet in each direction in sequence. The generator checks lengths, identifiers and duplicates. Both FortisWire modes require AEGIS-128L after DTLS authentication. The supervised worker can pack multiple packets. Each kernel endpoint processes one packet per record. WireGuard uses its native kernel peers, with transfer checks on both. The cyclic order places each implementation first, second and third once per workload.

CPU counts guest user, nice, system, IRQ and softirq ticks, minus an idle estimate. Memory subtracts final MemAvailable from the reading before setup. It includes VM noise, generators, page cache and setup costs, including different code loaded by each treatment. A negative change would mean more memory became available. Cgroup counters are unavailable and marked −1. This metric cannot estimate memory per subscriber. Three runs provide descriptive evidence only. There was no physical NIC, WAN latency, roaming, real Flutter device, sustained workload or bare-metal host OS in this comparison.

[Raw data](native.csv) · [Validator](native.py) · [Build and boot](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/tools/fortiswire/kernel-lab). Run `python3 -B papers/matrix/native.py` from node. The validator checks ordering, packet and byte counts, kernel encapsulation, rates, quantiles and measurement bounds. The [earlier run](native-first.csv) used a timer starting at interface activation. Its mixed medians were 2.984, 2.495 and 1.527 Gbit/s respectively. The table reports the full repeat after carrying the authenticated deadline into Linux. The two datasets remain separate.

The repeat used [Node 736cabd](https://github.com/FortisNet/node/commit/736cabd) and [Node OS 816ce69](https://github.com/FortisNet/node-os/commit/816ce69). Measured SHA-256 digests for the repeat follow. Rebuilds can differ with timestamps and toolchains.

    3a6c08b623a339bbd3971e27dfe62c2295b730533a1084954c5527d871d6978c  Image
    784601cc338f36dcf0d600e4c4397226bba21fa5426db39c87809b73b261fe83  arm.config
    005339e46e2e6706dac57922d2f8bfa0736e662f95ae6d47c4bb1e50e9b1a2b4  compare
    bc2a91f09a756f9a920bd0e6efd365609280bac18b9bf81eef6d0b031b1ce172  fortiswire
