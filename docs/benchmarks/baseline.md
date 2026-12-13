# Lab baseline

[Discovery](../architecture/current-system.md) describes the host. All Linux runs used isolated LinuxKit ARM64 loopback, CPU set 0–7 without pinning, no external NIC, no governor control, host frequency scaling unknown. Loopback MTU 65,536. Modelled path MTU 1,500. GCC 13.3, C++20, -O3, pthread. No traffic was sent to third parties. The kernel perf policy is restrictive and no privileged counters were enabled. CPU time includes sender and receiver, elapsed time includes validation. RSS is a process high water mark. No measured hardware cycles, branch/cache counters or energy data.

[Raw UDP](udp.csv) at 36b47af uses one nonblocking connected pair, 1,024 warmups, three 30,000 packet trials per size. All packets checked in order, fail on loss. Zero size in CSV means a repeating six-size mix. Each time sample includes send, receive and byte comparison. Times have clock quantisation. Bytes refer to UDP payload, plus 28 for the modelled outer IPv4/UDP. Ethernet, inter-frame gap and preamble are excluded. This is a serial syscall baseline, not forwarding capacity. Reproduce with the baseline target in vpn/Makefile and run the resulting binary.

[Upstream wireguard-go](wireguard-go.txt) at b3bc704ef0ee21a36298601a9e1e5ff90377ac52 used Go 1.23.4, CGO disabled, Linux ARM64, synthetic channel TUN MTU 1,420 and real UDP loopback. Build from the [pinned source](https://github.com/WireGuard/wireguard-go/tree/b3bc704ef0ee21a36298601a9e1e5ff90377ac52).

```sh
GOOS=linux GOARCH=arm64 CGO_ENABLED=0 go test -c -o wg.test ./device
# In a network-isolated Linux ARM64 environment
./wg.test -test.run '^TestTwoDevicePing$' -test.bench '^Benchmark(Latency|Throughput)$' -test.benchtime=1s -test.count=3 -test.benchmem -test.timeout=60s
```

Median ping and return 19,537 ns. Saturated receive median 2,015 ns/packet, four allocations/packet. Reported sent-minus-received proportion 0.1633–0.3081% includes in-flight packets at stop. Do not compare this to a timed send/receive or a hardware tunnel. The upstream test establishes a session before timing. Native Linux stock, tuned WireGuard, routed traffic and multi-client saturation require a staging network.

## Native kernel path in a disposable namespace

The LinuxKit VM includes kernel WireGuard. [run-kernel.sh](../../vpn/bench/run-kernel.sh) creates a network-disabled container, granting only namespace NET_ADMIN for two temporary interfaces with disposable credentials on tmpfs. The Docker VM supplies the kernel. Local source acceptance and reverse-filter settings are confined to this single namespace so both endpoints can coexist. No production configuration changes. Device-bound sends and matching positive encrypted peer transfer counters confirmed use of the tunnel (84,663,836 and 82,316,500 bytes in opposite directions including setup).

[Native measurements](kernel.csv) use inner IPv4 sizes including UDP, a 1,420-byte tunnel MTU, alternating directions, 512 warm-up packets per row followed by 6,144 packets, three trials, fail on missing or duplicate ID. Estimated outer bytes include 16-byte alignment, WireGuard overhead and IPv4/UDP, excluding handshake. The ready burst changes from one packet to 16 between waits. This measures workload sensitivity with unchanged kernel tuning. Sample quantiles are per burst. Unlike user-space crypto runs this includes poll wakeups and kernel scheduling. CPU columns omit kernel worker time. These numbers cannot rank production protocols.
