# FortisWire v1

The main sections cover the supervised worker. See the [private point profile](#private-point-profile) for separate peers, control records and Flutter integration.

**Status — Linux laboratory implementation.** FortisWire carries inner IP packets over authenticated DTLS datagrams. The application defines framing, peer admission, permitted routes and processing policy. OpenSSL implements DTLS. Linux supplies TUN interfaces, UDP sockets, scheduling and optional datagram offloads. The executable runs in userspace and needs neither the WireGuard driver nor a FortisWire kernel module.

This document describes the packaged worker in [fortiswire.cpp](../vpn/src/fortiswire.cpp). The [wire specification](protocol/specification.md), [threat model](security/threat-model.md) and [deployment inventory](deployment/fortiswire.md) cover related work. Labels such as Economy describe local scheduling decisions. They have no on-wire value.

The [standalone C++20 core](../vpn/fortiswire/README.md) exports a C ABI for plaintext diagnostics. The [qualification checklist](security/fortiswire-qualification.md) distinguishes tested behavior from outstanding release work. See the [worker comparison](benchmarks/worker/README.md) for local CPU, memory, latency and throughput.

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

1. Each role loads `ca.pem`, its role certificate and key, and an independently provisioned exact peer certificate. The [fixture](../vpn/tests/credentials.sh) makes disposable ECDSA P-256 identities. The expected peer name is `server.test` or `client.test`.
2. The [endpoint](../vpn/include/session.hpp) uses DTLS 1.2 with mutual X.509 authentication. The packaged executable fixes `ECDHE-ECDSA-AES128-GCM-SHA256`. Other suites exist for experiments. The executable does not negotiate performance modes by changing suites. Ticket use, session caching and renegotiation are disabled.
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

The sibling Node OS removal branch tests a kernel without WireGuard. The Node HTTP build omits peer management. No live service, firewall or DNS policy has been changed. The executable relies on Linux TUN and UDP interfaces. The physical NIC path, cross-host operation, roaming, congestion control, path MTU discovery, sustained overload, live queue resizing, credential lifecycle and independently administered clients remain unqualified. CPU pinning is experimental and cipher choice remains fixed. Prioritise the observed one-queue duplex and tail-latency regressions before promoting this policy outside the lab. See the [remaining engineering queue](../TASKS.md) and [migration requirements](deployment/fortiswire.md).

## Private point profile

The [private link lab](../vpn/point/README.md) uses [fortis-link](../vpn/src/link.cpp) and the Linux [fortiswired supervisor](../vpn/src/fortiswired.cpp). Both use the [same point worker](../vpn/include/point_worker.hpp). It connects two explicitly provisioned IPv4 UDP endpoints in separate Linux network namespaces. It requires the single ALPN offer `fortiswire/point/1`. The supervised worker requires `fortiswire/1`. Each rejects the other profile and checks the negotiated value after handshake. No profile fallback or session transfer between profiles is allowed.

### Authentication and approval

A supervisor supplies a nonblocking packet descriptor. The client knows the server address and port. The Linux supervisor accepts the configured client address, selects its source port on each new connection and passes the connected UDP socket to a child. Only one client can be active. Each role directory contains its own key, both leaf certificates and the trusted CA. The worker binds and connects its UDP socket, performs mutual DTLS 1.2 with ECDHE-ECDSA-AES128-GCM-SHA256, verifies the opposite role and checks the exact certificate pin. The handshake has a six-second deadline. There is no user-key enrollment or test-key exception in this path.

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

The Linux [client agent](../vpn/point/agent.py) uses exclusive netlink route creation. The client starts with no internet route. Closing its transient TUN removes the default route, including on worker death. See the [lab instructions](../vpn/point/README.md) for the Flutter TLS check. This lab provides no IPv6, session renewal, production device enrollment or operating-system VPN extension. It does not change the installed Node OS firewall.

## Android embedded test client

The Android Debug client uses the same exit worker and certificate checks as the Linux harness. [Supervisor](../vpn/include/point_worker.hpp) accepts explicit control descriptors and a credential directory. The Linux programs default to standard input and output and the current directory. Android supplies both ends of a bidirectional control stream to Kotlin and JNI and keeps the process working directory unchanged.

The Android VPN service holds the original TUN descriptor and passes a duplicate to the worker. The client reserves slot 1 in this lab. It sets the app route before transport setup, protects only the outer UDP socket, and waits for the authenticated slot before granting packet delivery. A connection requires the ready event and a separate HTTPS check for the verified UI state. If the worker exits, the service retains the original descriptor to prevent app fallback while the service remains alive. Explicit disconnect closes the control channel and releases the retained descriptor even when the system still holds a service binding. This does not provide an OS-enforced always-on policy.

### Android emulator routing and recovery

The disposable emulator can apply the VPN to all Android apps in the test user. In this mode the builder omits the per-app allowlist and marks the network metered. The debug launcher limits bandwidth to reduce incidental background downloads. The outer DTLS socket stays protected from the VPN route. Android installs the IPv4 default and blocks IPv6. The gateway still enforces its staging DNS and HTTPS restrictions.

After readiness, loss of the control socket schedules a new worker with a new UDP socket and a fresh authenticated handshake. The service keeps the original TUN and gives each worker its own duplicate. The retry delays are 1, 2, 4 and 8 seconds. Each successful handshake resets the budget and increments the association number. Flutter invalidates old HTTPS results when that number changes, including after suspension. Initial handshake failures and exhausted retries leave the route blocked until disconnect. Disconnect cancels pending work. This is recovery with the same short-lived test credentials. It does not renew or rotate device credentials.
