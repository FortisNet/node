# FortisWire v1

[Agent guide](FortisWire-agent-guide.md) · [Code map](FortisWire-agent-guide.md#2-pick-the-data-path) · [Verification and troubleshooting](FortisWire-agent-guide.md#5-verify-the-change)

FortisWire carries authenticated IP traffic over UDP. FortisNet Node OS includes a [built-in kernel driver](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/image/kernel/fortiswire) by default in new x86-64 builds. It supports single-packet AEGIS-128L records for restricted IPv4 UDP links. The standalone worker supports adaptive aggregation. The managed internet gateway uses a userspace TUN interface.

**Current scope.** A disposable Android emulator has routed traffic through a temporary Node OS gateway. The staging policy permits public HTTPS and selected DNS traffic. Production enrollment, unrestricted routing and long-duration operation remain open.

## Choose the right path

| If you want to understand… | Start here | What runs |
|---|---|---|
| CPU, throughput, bytes and RAM | [Performance](#performance-against-native-wireguard) | Two supervised workers on a Linux VM |
| Encryption and hardware choices | [Cipher selection](#cipher-selection) | AES-128-GCM or ChaCha20-Poly1305 based on both devices |
| Kernel and driver requirements | [Linux packet path](#4-linux-packet-path) | TUN, UDP, optional segmentation and gateway forwarding |
| A private client tunnel | [Point profile](#private-point-profile) and [device slots](#pooled-point-profile) | Pinned peers with private addresses |
| The Flutter internet test | [IPv4 exit](#isolated-ipv4-internet-exit) and [Android](#android-embedded-test-client) | One inner packet per encrypted record |

Sections 1–8 describe the [supervised worker](../vpn/src/fortiswire.cpp). The later sections describe the [point and exit worker](../vpn/include/point_worker.hpp). Both use the same record codec, but the supervised worker can combine packets and the current exit sends them individually. Their performance numbers are not interchangeable.

## Performance against native WireGuard

**In the mixed 64-packet burst test, FortisWire delivered 2.63× the throughput with 43% fewer busy CPU cores.** Kernel WireGuard used less measured memory. Results below are medians of three trials per workload on a single ARM64 Linux VM, with a 1,420-byte inner MTU. These are descriptive results, not a statistical significance test or an internet speed forecast.

| Mixed bursts, 64 packets in flight | FortisWire | Kernel WireGuard | What changed |
|---|---:|---:|---|
| Inner IPv4 throughput | 2.519 Gb/s | 0.957 Gb/s | 2.63× throughput |
| Estimated CPU, both endpoints and generator | 1.61 cores | 2.81 cores | 43% lower |
| Estimated busy cores per Gb/s | 0.635 | 2.940 | 78% lower per unit of throughput |
| p99 time to deliver the entire burst | 162 µs | 468 µs | 65% lower |
| Loopback bytes per 100 inner bytes | 106.64 | 110.87 | 3.8% fewer total bytes at the counter |
| Container memory increase | 7.18 MiB | 1.11 MiB | 6.07 MiB more for FortisWire |

**At the same rate**, both implementations sustained 100 Mb/s in the packet-train test. Estimated CPU fell from 0.417 to 0.155 busy cores, a 63% reduction. The time to complete 99% of the bursts fell from 1,390 to 913 µs. CPU estimates use VM-wide counters after subtracting idle background work. Memory includes two FortisWire processes and can miss kernel allocations. It cannot predict RAM per subscriber.

**Packet size matters.** FortisWire combined up to four queued packets in a record. For 64-byte bursts it achieved 3.68× throughput and the loopback counter recorded 37.4% fewer total bytes per unit delivered. A single 64-byte packet went the other way, with 135 bytes for FortisWire and 124 for WireGuard. For 1,400-byte bursts FortisWire delivered 4.42 versus 2.35 Gb/s. Segmentation can make loopback account for a group of packets under one header. Use a physical-link capture before estimating transfer costs.

[Explore the seven workloads](benchmarks/recheck/comparison.html) · [Methods and ranges](benchmarks/recheck/README.md) · [42 raw observations](benchmarks/recheck/raw.csv) · [Earlier local run](benchmarks/worker/README.md)

## Cipher selection

The [standalone worker](protocol/specification.md#standalone-aegis-128l-default) prefers AEGIS-128L when the hardware, library self-test and peer agreement permit it. Its DTLS fallback and the managed internet gateway follow the policy below. The kernel driver requires AEGIS-128L.

**The DTLS record path uses AES-128-GCM when both endpoints report hardware acceleration for AES and GCM authentication. If either endpoint lacks one of those features, or its hardware cannot be identified, the connection uses ChaCha20-Poly1305.** This applies to new DTLS sessions between updated peers in supervised, point, pool and internet-exit mode, including the Android debug client.

| Client | Server | Negotiated cipher |
|---|---|---|
| Accelerated | Accelerated | AES-128-GCM |
| Accelerated | Missing or unknown | ChaCha20-Poly1305 |
| Missing or unknown | Accelerated | ChaCha20-Poly1305 |
| Missing or unknown | Missing or unknown | ChaCha20-Poly1305 |

### How hardware support is detected

The [hardware check](../vpn/include/cipher_policy.hpp) runs locally when a worker creates its credentials. It checks two instructions because GCM uses AES for encryption and polynomial multiplication for its GHASH authenticator. AES support alone does not qualify. There is no CPU model database, startup speed test or per-packet probe.

| Platform | Runtime check | Both must be present |
|---|---|---|
| x86 and x86-64, including Node OS | [CPUID](https://www.felixcloutier.com/x86/cpuid) leaf 1, ECX | Bit 25 for AES-NI and bit 1 for PCLMULQDQ |
| ARM64 Linux and Android | [Linux auxiliary vector](https://docs.kernel.org/arch/arm64/elf_hwcaps.html) via `getauxval(AT_HWCAP)` | `HWCAP_AES` and `HWCAP_PMULL` |
| Apple silicon | `sysctlbyname` | `hw.optional.arm.FEAT_AES` and `hw.optional.arm.FEAT_PMULL` both equal 1 |

Virtual machines use the features visible to the guest. These checks indicate instruction availability. They cannot guarantee that a particular OpenSSL provider uses those instructions or that AES is fastest for every workload. Changing OpenSSL's benchmark capability masks does not change the operating system probe.

To inspect a built worker without opening a socket, loading keys or changing routes, run any of the following in the package directory.

```sh
./fortis-link --cipher-info
./fortiswired --cipher-info
./fortiswire --cipher-info
```

The command shows the detection source, both feature results and the **local** suite list in preference order. It cannot predict a remote peer's capabilities. After a successful handshake, [Endpoint::negotiated_suite()](../vpn/include/session.hpp) reports the actual suite.

### How the peers agree

Accelerated peers enable `ECDHE-ECDSA-AES128-GCM-SHA256` first and `ECDHE-ECDSA-CHACHA20-POLY1305` second. Other peers enable only [ChaCha20-Poly1305](https://www.rfc-editor.org/rfc/rfc7905.html#section-2). The server selects its first mutually supported suite during the normal DTLS 1.2 handshake. No custom capability message is sent. The visible suite list can reveal a device's preference.

The [session code](../vpn/include/session.hpp) checks that the dual-suite configuration includes both names because [OpenSSL can ignore unknown entries](https://docs.openssl.org/3.5/man3/SSL_CTX_set_cipher_list/). It validates the negotiated suite and ALPN before admission. Both suites keep mutual certificates, pinning, forward secrecy, full authentication tags and DTLS replay protection. The suite remains fixed throughout the session. Changing it requires fresh admission. AES-256-GCM stays confined to experiments. The separate TLS 1.3 stream experiment is unchanged.

**Upgrade both ends together.** An older AES-only binary can still talk to an accelerated peer. It cannot connect to a ChaCha-only peer. Without a common suite, setup fails without retrying under a different policy.

The [handshake tests](../vpn/tests/transport.cpp) cover all four combinations across all four DTLS profiles. The [primitive measurements](benchmarks/recheck/ciphers.md) and [worker measurements](benchmarks/point/memory.md) explain the performance tradeoff. With ARM CPU features restricted in the lab, ChaCha reduced combined worker CPU by 24–30%. The [original throughput misses](benchmarks/hardware/README.md) prompted a [duplex scheduling change](benchmarks/duplex/README.md). Physical phone battery use and sustained cross-host performance remain unverified.

### Supporting references

[Wire specification](protocol/specification.md) · [Threat model](security/threat-model.md) · [Deployment inventory](deployment/fortiswire.md) · [C ABI for plaintext diagnostics](../vpn/fortiswire/README.md) · [Qualification checklist](security/fortiswire-qualification.md)

## 1. Boundaries and ownership

The [supervisor](../vpn/tests/supervisor.cpp) runs in a disposable network namespace. It creates two transient point-to-point TUN interfaces and connects two loopback UDP sockets. A client and server process each own one DTLS association per queue. The [launcher](../vpn/tests/child.hpp) drops capabilities and sets no-new-privileges before executing a role. The test roles share a filesystem. Their separate working directories are a convenience for loading fixture credentials, not an isolation boundary.

| Worker descriptor | Contract | Used for |
|---|---|---|
| 3 | Connected, nonblocking IPv4 UDP with both addresses on 127.0.0.1 and nonzero ports | DTLS handshake and protected data. Duplicated privately on startup |
| 4 | Nonblocking TUN with IFF_TUN and IFF_NO_PI, named lab1 or lab2 | Inner IPv4 packets without a TUN prefix |
| 5 | Connected local AF_UNIX SOCK_SEQPACKET channel | Supervisor readiness, activation, lease ceiling, drain reports and shutdown |

The worker cannot select a remote address or create a route. The lab has no Internet gateway, public listener, device provisioning service or production node integration.

### Shared Linux engine

The [shared session fixture](../vpn/include/session_engine.hpp) maps a contiguous range of up to 65,536 inner IPv4 addresses to worker slots. Only a trusted controller may register an authenticated endpoint. The [key policy](../vpn/fortiswire/include/fortiswire/access.hpp) must approve the supplied key on admission and renewal. The desktop debug preview uses a separate test callback that accepts any sample key for simulation. No test callback is installed in the Linux worker.

Local destination lookup returns a generation-bound handle. The worker checks that handle, lease, transport state and every record member before forwarding. Revocation invalidates lookup. Renewal retains the same lease and invalidates the old generation. See the [10,000-session trial and mixed traffic checks](benchmarks/shared/README.md).

## 2. Admission and lifetime

1. Each role loads `ca.pem`, its role certificate and an independently provisioned exact peer certificate. Linux fixtures use a private key file. The Android debug client uses a [Keystore signing handle](#local-enrollment-and-linux-desktop-control). The [fixture](../vpn/tests/credentials.sh) makes disposable ECDSA P-256 identities. The expected peer name is `server.test` or `client.test`.
2. The [endpoint](../vpn/include/session.hpp) uses DTLS 1.2 with mutual X.509 authentication. The [hardware policy](#cipher-selection) controls the two approved suites. The executable does not negotiate performance modes by changing suites. Ticket use, session caching and renegotiation are disabled.
3. [ALPN](../vpn/include/fortiswire.hpp) carries the single 12-byte ASCII identifier `fortiswire/1` with a one-byte length of 0x0c. Both roles check the result. Missing, additional or incompatible offers fail setup. OpenSSL schedules handshake retransmissions. The worker allows up to 64 steps within four seconds.
4. After chain, name and protocol checks, the worker compares the peer certificate to its local pin. Each worker sends one ASCII R on the private channel. The supervisor waits for all roles to be ready before granting activation. A peer with the right name and a different certificate fails this test.
5. Each worker waits up to four seconds. The local [activation command](../vpn/include/activation.hpp) is ASCII G alone or G followed by an eight-byte signed native-endian steady-clock expiry in nanoseconds. This optional field is private to processes on the same host and ABI. An expired, malformed or oversized grant is rejected. A dated grant can shorten the four-minute local lease. No control bytes are sent to the DTLS peer.
6. The [worker](../vpn/fortiswire/include/fortiswire/worker.hpp) admits a route, policy and expiry under a handle containing owner, slot and generation. Stale, revoked, expired and wrong-owner handles cannot configure or forward. Closing the control channel stops the worker. A separate transport lifetime limits each endpoint to five minutes from construction or 1,048,576 successful application writes. These are lab limits.

DTLS owns key establishment, authentication tags, sequence numbers and replay processing. FortisWire adds no custom cipher or independent packet-number scheme. The application does not retransmit lost inner datagrams. Traffic sizes, timing and setup metadata remain observable. This implementation makes no traffic-analysis resistance claim.

## 3. Application record

The [codec](../vpn/fortiswire/include/fortiswire/record.hpp) emits one plaintext per DTLS application write. All multibyte fields in this table use unsigned network byte order.

| Offset | Size | Meaning |
|---|---:|---|
| 0 | 1 | Version 1 |
| 1 | 1 | Number of inner packets |
| 2 | 2 | Trailing zero padding length |
| 4 onward | 2 per member | Inner IP packet length, immediately followed by that packet |
| End | Declared padding | Zero bytes only |

The general codec accepts up to 16 members. The executable fixes the Balanced **record policy** at one to four members and zero padding in every scheduling mode. Its maximum plaintext is the smaller of 1,435 bytes and the DTLS data MTU. A single 1,420-byte packet needs 1,426 bytes. Two 512-byte packets need 1,032 bytes. The encoder stops before a member would exceed the budget. A receiver validates the complete record before handing any borrowed packet views to the TUN writer.

The lab routes 192.0.2.1 to 192.0.2.2 and the reverse. The route guard checks IPv4 version and fixed 20-byte header, total length, nonzero TTL, header checksum, allowed addresses and fragmentation flags. It permits UDP with matching length or TCP with valid header bounds. The worker enforces a 1,420-byte TUN limit. The guard does not independently verify transport checksums. IPv6, IP options, fragments and ICMP are outside this lab profile.

## 4. Linux packet path

The diagram shows the supervised benchmark. The [internet exit](#isolated-ipv4-internet-exit) replaces loopback with an external UDP path. Its server validates the client's leased source address before injecting the packet into TUN. Linux routes the packet, applies the forwarding policy and translates the source address on the uplink. Connection tracking maps replies back to the lease.

The Node OS x86-64 image disables `CONFIG_WIREGUARD`. It keeps `CONFIG_TUN`, IPv4 and IPv6 networking, network namespaces, connection tracking, nftables and masquerading. The worker uses ordinary UDP sockets. UDP segmentation and receive aggregation are optional optimizations in the supervised worker. OpenSSL performs authentication and encryption in both profiles. The custom OS kernel and the Docker host kernel have separate configurations.

See the [Node OS configuration and boot evidence](https://github.com/FortisNet/node-os/blob/fortiswire/remove-wireguard/docs/fortiswire-kernel-check.md) for the exact flags, image size comparison and cloud qualification limits.

```text
Sender kernel       IPv4 route -> TUN queue
Sender userspace    read -> route check -> pack -> DTLS write -> optional GSO batch
Linux UDP           connected socket -> loopback -> peer socket
Receiver userspace  optional GRO split -> DTLS read -> validate members -> TUN write
Receiver kernel     IPv4 input -> receiving application
```

### TUN and queues

The [fixture](../vpn/bench/tun_fixture.hpp) opens /dev/net/tun, creates an exclusive interface with TUNSETIFF and configures addresses, point-to-point destination and MTU. Multiple queues use IFF_MULTI_QUEUE and separate descriptors on the same device. The generator runs in the same isolated namespace. The worker checks its assigned interface with TUNGETIFF. Linux routes inner packets through these interfaces. TUN remains packet based and the worker performs a separate write for each delivered packet. See the [Linux TUN/TAP documentation](https://docs.kernel.org/networking/tuntap.html).

Each additional queue gets an independent connected socket pair, client, server and handshake. No association shares DTLS state across threads. The [benchmark placement helper](../vpn/bench/placement.hpp) can pin workers to allowed CPUs and reserve a generator CPU. Automatic processing leaves worker placement to Linux.

### UDP segmentation and receive aggregation

The [datagram BIO filter](../vpn/include/segmented_io.hpp) is inserted only on an authenticated association. In automatic mode it is installed on first demand. It handles ciphertext. The [Linux UDP interface](https://man7.org/linux/man-pages/man7/udp.7.html) provides two separate operations.

- **UDP_SEGMENT on sendmsg.** Within one bounded drain the filter collects adjacent datagrams with identical ciphertext lengths from one association. A change of length, the 32-datagram limit or the end of the turn flushes the batch. Linux receives the segment length as ancillary data. A single datagram takes the ordinary send path. The filter never combines keys, sessions or plaintext across records.
- **UDP_GRO on receive.** A two-entry recvmsg vector directs the first datagram into the OpenSSL buffer. For aggregates the filter preserves any unread prefix bytes and takes the segment length from ancillary data. The filter reconstructs each original datagram before passing it to OpenSSL. A shorter last segment is allowed. Missing metadata means a single datagram. Truncated payloads or control data, invalid lengths and unexpected metadata are discarded. A pending slice triggers a nonblocking poll so control messages still have priority.

A rejected segmented send with ENOPROTOOPT, EOPNOTSUPP, EINVAL or EMSGSIZE disables segmentation for that association and retries the original ciphertext separately. Partial or ambiguous results terminate the batch without replay. Failure to enable GRO leaves ordinary receives available. After GRO succeeds it stays on until teardown. Disabling it while an aggregate was queued caused a delivery failure in testing. The idle path instead releases storage only when no unread slice remains.

The send buffer can hold 32 × 1,472 bytes and the receive buffer 65,536 bytes. Together they reserve 110 KiB when both are allocated. Idle release returns the allocations to the allocator. Process RSS may remain elevated. A separate bounded [packet pool](../vpn/fortiswire/include/fortiswire/packet.hpp) holds 32 × 1,500 bytes. The worker allocates it on the first readable TUN event and releases it on an idle poll in automatic mode. Receive-only workers need no transmit pool. Codec scratch space, OpenSSL state and kernel socket memory are additional costs. The path still copies data and makes no zero-copy or hardware-offload guarantee.

## 5. Automatic processing

The [controller](../vpn/fortiswire/include/fortiswire/adaptive.hpp) observes counts and lengths of valid packets in a bounded turn. It reads no application payloads. Send and receive have separate state. Each [drain](../vpn/include/packet.hpp) starts at four, doubles on a full turn and halves at quarter occupancy or less, within one to 32. Send budgets count inner packets and receive budgets count decrypted records. A drain never waits to fill up.

After a mixed-size turn, automatic mode caps the next turn in that direction at eight packets on transmit or eight records on receive. A uniform multi-packet turn removes that cap. The worker reuses the session lookup and encoding budget within one send turn. Every record retains its lease and transport checks. [Two paired runs](benchmarks/duplex/README.md) improved duplex throughput by 4.9–10.0% over batch-only mode, at a cost of 1.1–9.0% more worker CPU per packet.

| Scheduling mode | Selection | Behaviour |
|---|---|---|
| Economy | Startup, eight consecutive turns of zero or one packet, or idle reset | Ordinary sends, no wait for batching, longer poll timeout after inactivity |
| Balanced | Multiple packets without sustained uniform demand | Adaptive drains and ordinary sends |
| Performance | Sustained same-size bursts | Attempt GSO only on uniform multi-packet sends. Enable GRO on receive promotion |

The score begins at zero and saturates at eight. A uniform turn of at least four packets earns two points. Mixed lengths cost two points and smaller uniform turns cost one. Performance starts at six and ends at two or below. An isolated mixed burst bypasses GSO immediately even before demotion. These are testable heuristics. They do not classify traffic by application, measure CPU utilisation directly or promise a latency target.

After an active worker encounters a 100 ms idle poll, both controllers and drain budgets reset and unused offload buffers are released. The idle polling timeout becomes one second, bounded by the lease. Data and control readiness wake the poll immediately. No timer delays the first packet to collect a batch.

| Invocation after role | Processing |
|---|---|
| No flag or `--auto` | Automatic mode with lazy BIO and buffer allocation |
| `--batch` | Adaptive drains without the offload filter |
| `--segments` | Adaptive drains with the offload filter installed at setup |
| `--scalar` | Previous control with one receive record and up to four outgoing packets per poll turn |

## 6. Group renewal and failure handling

The [group supervisor fixture](../vpn/tests/group.hpp) exercises local coordination. The [scenario](../vpn/tests/group.cpp) pauses injection and verifies all expected deliveries before changing topology. The standalone worker cannot resize its TUN device independently.

- **Queue demand.** The fixture supplies actual offered burst width and flow count to QueueDemand. Three consecutive samples with at least 32 outstanding packets, eight flows and five available CPUs select two queues. Eight consecutive samples with at most four outstanding packets, at most one flow or fewer than five CPUs select one. Changes recreate the disposable topology at a drained boundary. This is a controlled test of the policy, not live flow migration.
- **Renewal.** Replacement processes authenticate on fresh UDP pairs before the old group is stopped. They wait for activation on the existing TUN queues. The supervisor sends Q over each private sequenced channel. Each old worker disables TUN reads, keeps receiving peer traffic and reports its sent and delivered packet counts as two local uint64 values. The supervisor polls until both directions match per lane, bounded by one second and the remaining lease. A failed drain closes the group. The test injects 16 ordered packets while paused and verifies delivery after activation. A separate producer also sends in both directions across three successive replacements, including eight packets per direction while each old generation is paused. Queue overflow and lost packets can still interrupt service. The supervisor stops the old workers, then grants the replacements the same absolute expiry. It never copies DTLS state. This test assumes the same fixture credentials and route throughout.
- **Worker loss.** On a failed channel health check the supervisor shuts down every channel before waiting for child exits. The test kills one worker and rebuilds the topology with new TUN queues, sockets and handshakes under the original expiry. Detection occurs when the test polls. Activation messages are sequential. This is neither atomic distributed activation nor uninterrupted recovery under live load.
- **Expiry.** A dated grant cannot exceed the local four-minute ceiling. The short-lease test verifies shutdown even when idle. A real authority for issuance, revocation and renewal remains a deployment prerequisite.

## 7. Reproduction and evidence

Run from the node checkout with [Docker prerequisites](../vpn/README.md), a disposable Linux network namespace, /dev/net/tun and the verified OpenSSL archive. The package script requires a new destination. The lab grants NET_ADMIN inside its isolated container to the supervisor. Do not launch these fixtures on a production network.

```sh
set -eu
out=$(mktemp -d)
sh vpn/build-fortiswire.sh "$out/package"
sh vpn/tests/fortiswire.sh "$out/package"
sh vpn/lab.sh test
sh vpn/lab.sh asan
FW_QUEUE_RUN=adaptive sh vpn/tests/fortiswire.sh "$out/package" > "$out/results.csv" 2> "$out/run.log"
python3 -B vpn/bench/segment_report.py "$out/results.csv" > "$out/measurements.md"
python3 -B -m unittest discover -s vpn/bench -p 'test_*.py'
```

The [automatic processing report](benchmarks/adaptive/README.md) includes raw results, counter interpretation and regressions. The [offload tests](../vpn/tests/segmented.cpp) cover transitions, buffered slices, forced unsupported operation, oversize metadata, replay, partial sends and idle release. [Ownership tests](../vpn/tests/worker.cpp) exercise stale and wrong-worker handles.

## 8. Release boundary

The sibling Node OS removal branch tests a kernel without WireGuard. The Node HTTP build omits peer management. The staging launcher temporarily changes forwarding and firewall rules on a dedicated test host and cleans them up at exit. Node OS starts no persistent VPN service by default. The executable relies on Linux TUN and UDP interfaces. The physical NIC path, sustained cross-host performance, physical carrier roaming, congestion control, path MTU discovery, sustained overload, live queue resizing, credential lifecycle and independently administered clients remain unqualified. CPU pinning is experimental. The cipher is selected at handshake. Prioritise duplex CPU cost and tail latency before promoting this policy outside the lab. See the [remaining engineering queue](../TASKS.md) and [migration requirements](deployment/fortiswire.md).

### Authenticated roaming on managed gateways

For devices that change networks, the operator can set one slot to `roam`. Fixed slots keep their existing address filters. The mobile app keeps its local virtual interface during recovery and starts a fresh handshake on a new UDP socket. A [DTLS cookie](protocol/specification.md#managed-roaming-admission) checks that the new address can receive a challenge. Only mutual authentication, the exact device pin and a protected grant authorize the new session. Linux still provides ordinary UDP and TUN interfaces. This change requires no kernel patch or additional mobile entitlement.

A disposable Android emulator recovered internet access on the original TUN after 50 seconds offline. The Node OS gateway observed a different outer IPv4 address before revocation. This was a controlled relay change on a private bridge. Existing TCP streams can break. See the [gateway deployment guide](../../node-os/docs/fortiswire-managed-gateway.md#authenticated-roaming) for configuration and exposure limits.

## Private point profile

The [private link lab](../vpn/point/README.md) uses [fortis-link](../vpn/src/link.cpp) and the Linux [fortiswired supervisor](../vpn/src/fortiswired.cpp). Both use the [same point worker](../vpn/include/point_worker.hpp). It connects two explicitly provisioned IPv4 UDP endpoints in separate Linux network namespaces. It requires the single ALPN offer `fortiswire/point/1`. The supervised worker requires `fortiswire/1`. Each rejects the other profile and checks the negotiated value after handshake. No profile fallback or session transfer between profiles is allowed.

### Authentication and approval

A supervisor supplies a nonblocking packet descriptor. The client knows the server address and port. The Linux supervisor accepts the configured client address, selects its source port on each new connection and passes the connected UDP socket to a child. Only one client can be active. Each role directory contains its own key, both leaf certificates and the trusted CA. The worker binds and connects its UDP socket, performs mutual DTLS 1.2 with [hardware-aware cipher selection](#cipher-selection), verifies the opposite role and checks the exact certificate pin. The handshake has a six-second deadline. There is no user-key enrollment or test-key exception in this path.

[PointState](../vpn/include/point_state.hpp) uses a seven-byte encrypted application control record. Multi-byte fields use network byte order.

| Offset | Bytes | Meaning |
|---|---:|---|
| 0 | 1 | Control type 2 |
| 1 | 1 | Sender role, 0 client or 1 server |
| 2 | 1 | Phase, 0 pinned, 1 local grant, 2 closing |
| 3 | 2 | Sender sequence, starting at 1 |
| 5 | 2 | Highest received sequence from the other role, initially 0 |

Each peer emits its first control after pin verification. Receipt of a fresh acknowledgement of a local control triggers P on the local supervisor channel. The supervisor can configure its adapter and send G. The worker then advertises its grant. It starts forwarding and emits R only after both grants. The Linux client agent also verifies a DNS response over the route before reporting success to Flutter. A single local grant cannot activate both ends.

Controls repeat every 200 ms during setup and normally once per second while active. When a send is due and the last advancing acknowledgement is at least 2.5 seconds old, the worker schedules the next control in 250 ms. A fresh acknowledgement restores normal scheduling on the next send. Sending probes and receiving data do not extend either deadline. Setup must finish within six seconds after the handshake. Duplicates do not refresh liveness. Six seconds without an advancing acknowledgement, a malformed control, reflected role, impossible acknowledgement, local channel loss or peer close ends the link. Each association expires after four minutes, even with continuous traffic. X or EOF requests teardown and a best-effort close record. A new connection requires a fresh handshake.

### Packet handling and kernel boundaries

The point, pool and exit paths share a 16 KiB scratch buffer between directions. Once inbound delivery returns, the worker reads one outbound packet directly into the buffer after six reserved header bytes. The [in-place encoder](../vpn/fortiswire/include/fortiswire/record.hpp) checks the route and writes the existing header. The adapter reads up to 1,500 bytes so an oversized datagram cannot masquerade as a valid 1,420-byte packet through truncation. This reuse depends on synchronous delivery. An asynchronous queue would need its own storage.

[Linux point measurements](benchmarks/point/memory.md) show about 48 KiB less resident stack per endpoint. The supervised worker measured against WireGuard still uses a packet pool for batching.

The point worker delivers complete IP packets to a nonblocking adapter. It retries an interrupted adapter write once. A full adapter queue (EAGAIN, EWOULDBLOCK or ENOBUFS) or repeated interruption discards that individual packet. The worker keeps servicing the control channel and other packets without growing a userspace queue. TCP can retransmit, while UDP applications may see loss. Short writes and permanent adapter errors end the session. DTLS writes retain their existing fail-closed behavior. See the [pressure tests](../vpn/point/README.md#controlled-loss-and-backpressure).

The Linux client agent creates an exclusive nonpersistent TUN called `fwpoint0` and passes ownership of its final descriptor to the worker. In its own namespace the server supervisor creates a matching interface and retains a descriptor until worker shutdown. With both pins verified it sets MTU 1420 and a point-to-point route between 192.0.2.1 and 192.0.2.2. The packet codec limits direction, addresses and IPv4 transport to TCP or UDP. Transmit uses one packet per record. Receive accepts validated records within the Balanced count and MTU limits without padding. No shared supervisor, adaptive segmentation, public listener, NAT, default route or host resolver changes are involved. The [supervised worker measurements](benchmarks/point/README.md) apply only to that other executable.

The Linux client queries the peer directly on UDP 53 for the synthetic A record `fortis.test`. The separate portable diagnostic uses a datagram socket pair and a constructed IP packet without creating an interface. Both modes can exercise encrypted transport. Only the Linux TUN test routes kernel-generated traffic. Flutter runs on the control host and has no permission to specify keys, endpoints or routes through this interface.

## Pooled point profile

The optional [pool mode](../vpn/point/README.md#concurrent-clients) uses the existing DTLS, mutual certificate, liveness and packet checks. The ALPN is exactly `fortiswire/pool/1`, prefixed by the length byte 0x11 in the offer. Both roles enforce that selection. Fixed point clients and pooled listeners reject each other. The supervised binary excludes pool negotiation.

### Address assignment

Each encrypted control record has the seven bytes of the private point profile followed by a one-byte device slot at offset 7. The total length is eight bytes. The server sends its configured slot, 1 through 32, starting with the first control. A client initially sends zero only in the pinned phase without an acknowledgement. Once it receives a valid server slot it echoes that slot. A server rejects any other nonzero value. A client rejects zero, out-of-range values and subsequent changes. The ordinary sequence, role, phase and acknowledgement checks still apply.

The client worker sends P followed by the slot byte on the private supervisor channel. The agent validates the slot before configuring TUN. Neither side forwards before the two grants. Slot 1 maps to 192.0.2.1 and subsequent slots to 192.0.2.3 through 192.0.2.33. The gateway is 192.0.2.2. Each worker validates both addresses on every outgoing and incoming packet with the [lease route](../vpn/include/point_lease.hpp). The server selects the route from its reservation. No client-supplied address becomes a route.

### Ownership and scope

The [Linux daemon](../vpn/src/fortiswired.cpp) reserves a consecutive port per device and rejects duplicate certificate pins, privileged ports, range overflow and more than 32 devices. It binds all ports before starting any supervisor. Each supervisor closes the other listeners and owns an individual transient TUN for its active peer. An ordinary authentication failure or disconnect returns only that supervisor to its listening state. Losing a supervisor terminates the group. A new connection requires a new handshake, even on the same reservation.

The configuration supplies a stable ordering, pins and outer IPv4 constraints. The client learns its private address at connection time. Changing device order changes reservations on restart. The lab supplies no persistent allocation database, account enrollment, live revocation or default internet route.

## Isolated IPv4 internet exit

The experimental `fortiswire/exit/1` ALPN uses the pooled certificate and address assignment flow. The server selects a device by listener and allowed outer IPv4 source, then verifies the exact client certificate against the configured pin. The client checks its server pin. Both need an authenticated grant before forwarding. The [transport tests](../vpn/tests/transport.cpp) check that private and pooled peers cannot negotiate this mode. The supervised worker retains its existing profiles.

Each data record contains one unpadded IPv4 packet up to 1420 bytes. The [exit validator](../vpn/include/exit_route.hpp) takes only the remote address from the packet. The lease fixes the source on upload and the destination on download. Both peers apply the same rules before delivery, including IPv4 header checksum, length, fragmentation and TCP or UDP header checks. The reserved address exclusions are explicit. They cannot establish whether a particular address belongs to a provider's internal network. Deployments need separate egress policy.

The local Node OS test uses Linux TUN, conntrack, forwarding and nftables masquerading in an isolated namespace. The firewall denies access from the tunnel to the gateway itself and allows public TCP 80/443 and UDP DNS to 1.1.1.1. Return traffic requires established state. The Docker Desktop gateway opts into TCP checksum completion for received virtual NIC segments with unfinished checksums. Leave `FORTIS_DOCKER_RX_OFFLOAD` unset on real hosts.

The Linux [client agent](../vpn/point/agent.py) uses exclusive netlink route creation. The client starts with no internet route. Closing its transient TUN removes the default route, including on worker death. See the [lab instructions](../vpn/point/README.md) for the Flutter TLS check. This IPv4 fixture has no production device enrollment or operating-system VPN extension. The dual-stack and mobile renewal fixtures are described below. It does not change the installed Node OS firewall.

## Android embedded test client

The Android Debug client uses the same exit worker and certificate checks as the Linux harness. [Supervisor](../vpn/include/point_worker.hpp) accepts explicit control descriptors and a credential directory. The Linux programs default to standard input and output and the current directory. Android supplies both ends of a bidirectional control stream to Kotlin and JNI and keeps the process working directory unchanged.

The Android VPN service holds the original TUN descriptor and passes a duplicate to the worker. The client reserves slot 1 in this lab. It sets the app route before transport setup, protects only the outer UDP socket, and waits for the authenticated slot before granting packet delivery. A connection requires the ready event and a separate HTTPS check for the verified UI state. If the worker exits, the service retains the original descriptor to prevent app fallback while the service remains alive. Explicit disconnect closes the control channel and releases the retained descriptor even when the system still holds a service binding. This does not provide an OS-enforced always-on policy.

### Android emulator routing and recovery

The [London staging report](benchmarks/duplex/android.md) covers automatic AES-128-GCM and a ChaCha20-Poly1305-only gateway with the same Flutter APK. Both passed five independent exit-IP checks and recovered after a gateway outage. The initial AES HTTPS check needed a retry.

The disposable emulator can apply the VPN to all Android apps in the test user. In this mode the builder omits the per-app allowlist and marks the network metered. The debug launcher limits bandwidth to reduce incidental background downloads. The outer DTLS socket stays protected from the VPN route. The default Android profile installs the IPv4 default and blocks IPv6. The gateway still enforces its staging DNS and HTTPS restrictions.

After readiness, loss of the control socket schedules a new worker with a new UDP socket and a fresh authenticated handshake. The service keeps the original TUN and gives each worker its own duplicate. The retry delays are 1, 2, 4 and 8 seconds. Each successful handshake resets the budget and increments the association number. Flutter invalidates old HTTPS results when that number changes, including after suspension. Initial handshake failures and exhausted retries leave the route blocked until disconnect. Disconnect cancels pending work. This is recovery with the same short-lived test credentials. It does not renew or rotate device credentials.

### Mobile session refresh and per-device suspension

The [point worker](../vpn/include/point_worker.hpp) reports the negotiated suite to Android only after pin validation, slot confirmation and reciprocal grants. The local control stream sends P, the slot byte, waits for G, then sends A for AES-128-GCM or C for ChaCha20-Poly1305 followed by R. Desktop supervisors still receive the original events. These extra bytes never cross the network.

The [refresh policy](../vpn/include/point_state.hpp) asks an active mobile client to retire its association at 210 seconds, 65,536 writes remaining, or 983,040 received records, whichever comes first. A receive count can underestimate peer writes during loss. The independent four-minute lease, six-second acknowledgement timeout and DTLS lifetime limits still apply. The worker sends an encrypted close and signals N locally. Android keeps its TUN, waits 250 ms for the gateway to release its port and starts a fresh pinned handshake. This consumes the first recovery attempt. Packet loss and an interruption are possible. The old and new keys never overlap in this path. A new handshake does not rotate the enrolled certificate.

The [Linux supervisor](../vpn/src/fortiswired.cpp) checks for a file named `revoked-1` in its trusted working directory for slot 1, `revoked-2` for slot 2, and so on. In a disposable pool, create the corresponding empty marker to disconnect that slot and deny admission. The active loop checks every 200 ms plus scheduling and shutdown time. Lookup errors also deny admission. Removing the marker restores eligibility for the originally loaded pin. To replace a compromised pin, leave the marker in place while replacing the certificate and restarting the supervisor. The marker is local to that credential directory and does not implement fleet revocation.

A nonblocking adapter may now supply up to four outbound packets per poll when UDP input is idle. A duplex wakeup processes one per direction. Each packet still gets its own validation and DTLS record. The [paired loopback trials](benchmarks/mobile/README.md) measured lower burst CPU with little duplex change. The shared Linux benchmark and the per-device gateway remain separate paths.

### Shared admission and dual-stack development profile, 14 December 2026

The [shared gateway](../vpn/include/shared_gateway.hpp) replaces the per-device supervisor tree in opt-in lab runs. One child handles multiple devices in a single poll loop. Only the parent can configure a TUN. Each slot gets a bound UDP port, a pinned leaf and a route. A new source port can start one candidate while the incumbent carries traffic. The supervisor checks the slot before passing a new TUN descriptor. During renewal the child keeps the same descriptor, requires a new pinned handshake and reciprocal grants, then changes the data owner. A failed pin does not acquire the adapter. The whole pool shares a failure domain and processing thread. This implementation is separate from the high-count benchmark fixture.

The local Android launcher opts in to overlapping admission. N now means prepare a successor on that path. Once the new worker confirms the expected slot, Android requests H from the old worker. Its H acknowledgement ends all adapter I/O and parks the old socket for at most six seconds. Android then sends G to the candidate. After R, the app closes the parked channel and starts a fresh HTTPS check. The original close-and-retry behavior remains for staging. Android reports per-association time and inner bytes. It clears counters and proof on replacement.

The [exit/2 wire contract](protocol/specification.md#exit-profiles-and-authenticated-replacement) adds IPv6 inside an IPv4 DTLS transport. A Linux client installs its own /128 and a default IPv6 route. Each server slot has a separate /64. Tests exercise two internal bridges, a simulated destination and both forwarding directions. The public internet test only demonstrates IPv4 egress. The stock Node OS image and the default Android IPv4 protection policy remain unchanged.

### Local enrollment and Linux desktop control

Both Android test launchers supply a fresh 32-byte challenge. The app generates a signing-only P-256 key in Android Keystore. It signs the ASCII string `FortisWire enrollment v1` followed by one LF, the challenge and the DER SubjectPublicKeyInfo using ECDSA with SHA-256. Only the public key and proof return to the issuer. The issuer consumes the challenge, verifies the proof and issues a certificate for the gateway to pin. The app checks the leaf against its Keystore key.

Before the first connection, the trusted launcher requests a single profile activation. A distinct Keystore HMAC-SHA256 key authenticates the device public key, client and server leaves, CA, endpoint, scope and handover, dual and public markers. Fields have fixed order and four-byte big-endian lengths. Absent markers use 0xffffffff. An empty marker has length zero. The app verifies this tag before establishing the TUN and on each new worker. An invalid profile requires fresh provisioning.

For each handshake, a process-local [OpenSSL signature provider](https://docs.openssl.org/3.5/man7/provider-signature/) delegates the bounded handshake transcript to Android through JNI. The key object contains the public point. A thread-local signer must match it. This permits overlapping authentication without sharing JNI references between workers. The app rejects legacy private key files. DTLS peer verification and data record encryption are unchanged. Hardware backing, remote attestation and account authorization are separate release requirements.

The local Android public transport option permits general public IPv4 TCP and UDP with private and reserved ranges excluded and port 53 restricted to the designated resolver. It does not police DNS encapsulated in other traffic. The default local emulator and cloud staging keep narrower forwarding. The public option was exercised using HTTPS, DNS and an independent TCP 80 connection. Suspending the gateway made that TCP probe time out. Restoring admission recovered it on the same Android interface. An independent Android NTP probe received matching UDP 123 replies before and after a 210-second renewal. It timed out during suspension and recovered afterward. Android tun0 kept index 18 and the gateway fwpoint0 kept index 12 through the scheduled replacement. These were individual requests. Continuous mobile stream survival remains unproven.

The [direct Linux desktop agent](../vpn/point/README.md#direct-linux-desktop-control) accepts only the configured UID on a local socket. In an isolated Linux client the unprivileged test caller verified HTTPS and teardown. The test also exercised wrong-user and wrong-command denial. The separate Flutter relay test demonstrates the desktop UI and encrypted internet checks through a guest. Neither test qualifies a workstation-wide VPN.

### Mobile dual stack and shared gateway admission

The local debug app can opt in to exit/2. It freezes the profile when it creates the VPN, before opening a worker. Each new association, including retries and overlapping renewals, receives that choice through JNI. The app never changes the process environment to select its profile. Android retains the slot-one IPv4 address, installs fd46:5700:1::1/128 and routes both address families through the same TUN. It keeps the IPv4 resolver. A mismatched server profile cannot negotiate a fallback.

The local firewall forwards IPv6 only to an echo service in a separate network namespace on a private bridge. The simulated destination terminates on the backend loopback. A 1,372-byte UDP payload plus headers tests the 1,420-byte inner MTU. A separate TCP socket remains open across scheduled renewal. The probe compares each payload byte, checks the active Android network and never reconnects. This test cannot establish public IPv6 connectivity, zero packet loss or continuity across physical network changes.

The [gateway loop](../vpn/include/shared_gateway.hpp) handles adapter delivery as a separate poll event. The restricted child continues to process active clients while the privileged parent configures a new TUN. A pending slot waits at most two seconds for activation, then rejects its candidate. Only one reply may be outstanding per slot. A cancelled slot cannot accept another candidate until it discards the late reply. The worker checks approval and lifetime again before promoting the candidate. Renewals reuse the existing descriptor. A failed parent still affects its pool.

### Linux resolver policy test

The Node OS harness runs [exit_check.py](../vpn/point/exit_check.py) inside a disposable Linux network namespace. With the normal and broader IPv4 profiles, the configured resolver must work and HTTPS must verify. The test also sends one UDP datagram and attempts one TCP connection to an alternate resolver on port 53. Both must hit the end of the forward chain with its default drop policy. An independent higher-priority-number chain counts and blocks anything that got through. Its counter must stay at zero. This test covers traditional DNS only. It cannot detect encrypted queries inside ordinary web traffic or fallback through a second physical interface.

## iOS packet tunnel

The Flutter checkout at `76de332` contains the app and extension. Runner uses NETunnelProviderManager. The PacketTunnel extension owns the connected UDP socket, DTLS session, packet pump, lease validation and network settings. The wire format is unchanged. See `vpn/ios/README.md` for Xcode and test issuer commands.

- **Enrollment.** The operator supplies an authenticated invitation containing the disposable issuer public key and a fresh challenge. The device requests a Secure Enclave signing key. It uses the same P-256 proof format as the Android issuer. The test issuer signs the exact profile bytes prefixed by `FortisWire iOS profile v1` and LF. The signed data binds the challenge, gateway, slot, dual-stack choice, trust anchor and leaf certificates. The operator is responsible for account approval and correct initial trust. A malicious invitation can substitute its own issuer.
- **Connection.** The extension checks the signed profile and its digest, then supplies a signing handle and public certificate files to the [point worker](../vpn/include/point_worker.hpp). The native worker handles authenticated negotiation and packet validation. The extension accepts the expected slot and suite indication before installing network settings. IPv4 and IPv6 default routes are requested. IPv4-only profiles discard IPv6. DNS uses 1.1.1.1. No Multipath TCP capability is needed by this UDP path.
- **Recovery.** The iOS path uses a fresh association on scheduled renewal. The old session closes first. The provider retains settings and pauses forwarding while reasserting. Retries are bounded and old packet reads are discarded. The user must disconnect and reconnect after exhaustion. There is no guarantee of uninterrupted streams, DNS isolation or protection after an OS-level stop.

On 14 December 2026 the Apple Silicon host exercised operator proof verification, rejection of mismatched or corrupted profiles, both AES-128-GCM and ChaCha20-Poly1305, IPv4 and dual-stack ALPN, and bidirectional 1,420-byte packet exchanges. This used the iOS C++ bridge with a disposable software SecKey, host OpenSSL and loopback UDP. Six simulator tests covered packaging, control sequencing, retries, routing policy, stale reads and datagram boundaries. The unsigned ARM64 Release app included the extension and OpenSSL license. Local signing failed because development profiles were missing for both IDs. No physical iPhone tunnel, Secure Enclave handshake or live internet forwarding on iOS was verified.
