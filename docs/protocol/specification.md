# FortisWire v1 lab datagram protocol

Experimental, private test endpoints only. No WireGuard interoperability or public listener. This specifies an application protocol inside an existing secure datagram transport. It does not specify a new cipher.

The sections below define the supervised profile. The [private point profile](../FortisWire.md#private-point-profile) uses a separate ALPN identifier, the 18 ASCII bytes `fortiswire/point/1` prefixed by 0x12. It adds encrypted control records and independently configured endpoints. Both profiles enforce exact negotiation. A connection cannot switch between them.

The [pooled profile](../FortisWire.md#pooled-point-profile) has a separate 17-byte ALPN identifier and an eight-byte encrypted control payload. A server reservation determines the route. The single-peer and supervised profiles retain their original framing.

## Version agreement

The client must offer exactly one ALPN protocol, the 12 ASCII bytes `fortiswire/1` prefixed by the length byte 0x0c. The server selects that value. Both roles require the selected value before admitting the session. Missing ALPN, a different version and extra offers are incompatible. This is a private lab identifier with no claim of registration. Earlier unversioned lab peers require an update on both ends. The name can be visible during setup. The independent TLS stream experiment remains outside this datagram negotiation.

## Association

One connected IPv4 UDP pair per session with ephemeral ports and loopback addresses. OpenSSL [DTLS 1.2](https://www.rfc-editor.org/rfc/rfc6347) with mutual X.509 authentication against an ephemeral test CA, expected DNS identities server.test and client.test, ephemeral ECDH, ECDSA P-256 credentials and one negotiated AEAD. The [hardware policy](../FortisWire.md#cipher-selection) applies to all DTLS profiles. When both AES and carry-less multiplication are detected, enable ECDHE-ECDSA-AES128-GCM-SHA256 followed by [ECDHE-ECDSA-CHACHA20-POLY1305](https://www.rfc-editor.org/rfc/rfc7905). Otherwise enable only the latter. Use server preference, require a locally permitted result and retain the full 16-byte tag. AES-256-GCM is a lab control only. No renegotiation, ticket resumption, early data, opportunistic downgrade or application data before both Finished messages. No password on the wire. The client and server must agree on the suite. A mismatch terminates setup.

The transport owns record numbers, nonces, replay checks and traffic secrets. Its visible epoch and sequence are not duplicated in the inner record. No change to the established key schedule, no custom header protection and no traffic-secret export. One worker exclusively owns each association. Limit a lab association to 2^20 successful application sends per direction or five minutes, whichever comes first. Retire on fatal error, rebind or exhaustion. Replace via a fresh authenticated association without moving replay state, accepting old keys or extending lease authority. This is a conservative lab cutoff, not a validated operational key lifetime. Production must also bound failed authentications, total blocks, rate and lifetime under independent review.

### Managed roaming admission

The managed shared gateway can mark an individual IPv4 slot `roam`. This does not change ALPN or the encrypted payload. A client from a new UDP tuple starts a new DTLS 1.2 handshake on the assigned port. The unconnected listener uses [OpenSSL DTLSv1_listen](https://docs.openssl.org/3.5/man3/DTLSv1_listen/) to issue HelloVerifyRequest and check the cookie before connecting UDP and continuing with the buffered ClientHello. The first hello must fit in one datagram. The gateway accepts handshake datagrams of 67 to 1500 bytes at this stage.

The 32-byte cookie is HMAC-SHA256 under a random per-slot key generated in the worker. Its inputs are the source IPv4 address and UDP port in network byte order followed by a 64-bit local monotonic ten-second window number in host byte order. Only the issuing worker interprets this opaque value. The current and previous windows are accepted. Restart invalidates all cookies. A cookie can be reused at the same tuple during its short lifetime. It proves return reachability only.

The full handshake must authenticate the device under the provisioned CA and match the slot's currently pinned leaf. Protected assignment and grant confirmation and the registry checks still apply. An unverified candidate cannot forward packets or replace an active association. A successful reconnect reuses the assigned inner address with fresh traffic keys. There is no in-place record migration or promise of TCP continuity.

## Application plaintext

One application write is one DTLS record. Unsigned multibyte integers use network order.

| Offset | Width | Meaning |
|---|---:|---|
| 0 | 1 | Version 1 |
| 1 | 1 | Number of packets, 1–16 |
| 2 | 2 | Trailing zero padding length, 0–127 |
| 4 | variable | Repeat a two-byte length followed by exactly that many bytes of one complete inner IPv4 packet |
| end minus padding | variable | Exactly the declared zero bytes |

Reject unknown version, invalid count, truncation, trailing data, noncanonical padding and any invalid inner packet. The lab accepts IPv4 without options or fragmentation, UDP with consistent lengths or TCP with a bounded data offset, valid IPv4 header checksum, nonzero TTL and exactly the provisioned source and destination. Sinks are in-memory test consumers or a pair of disposable TUN interfaces. The receiving kernel validates TCP/UDP checksums on the TUN path. No IP forwarding entitlement follows from authentication. Validate all members before exposing any. A failure yields no application reply.

## Bounds and profiles

The lab outer IPv4 MTU is 1,500. Reserve 28 IP/UDP bytes and at most 37 DTLS application bytes (13 header, 8 explicit AES-GCM bytes and 16 tag). ChaCha uses 29 DTLS bytes with no explicit nonce. Keep the same cap for both suites. Cap plaintext at 1,435 and at the negotiated data MTU if smaller. Zero-filled padding rounds up to a chosen boundary only when the result fits. No application fragmentation. Split groups before exceeding budget. Packet descriptors never cross peers. No waiting for a larger batch. A lost record loses all members.

| Profile | Backend | Aggregation | Length policy |
|---|---|---|---|
| Ultra Performance | DTLS | up to 16 ready packets | none |
| Balanced | DTLS | up to 4 ready packets | none |
| Enhanced Privacy | DTLS | up to 4 ready packets | optional 128-byte buckets |
| Restricted Network Connectivity | explicit TLS 1.3 over local TCP | one | none |

Profile choice is local and independent of authentication. Low latency uses one packet, throughput drains the largest ready prefix, energy mode must be evaluated on real clients before recommending settings. No dummy traffic. Interoperable transport negotiation, dynamic PMTU, roaming, general IPv6 interoperability and congestion control require further design. See the [threat model](../security/threat-model.md).


## Stream experiment

Select the stream backend explicitly before admission. Use standard [TLS 1.3](https://www.rfc-editor.org/rfc/rfc8446), the same mutual certificate identities, a single TLS_AES_128_GCM_SHA256 suite, no tickets or early data and a fresh connection per session. Prefix each v1 plaintext with its unsigned two-byte big-endian byte length inside TLS. Reject lengths outside 34–1,435 before reading the body. Buffer at most one partial frame per session. Never deliver a partial frame. A fatal read, invalid length or incomplete write retires the connection. The lab does not implement retries under TCP backpressure. The backend cannot switch in an existing lease. TCP segmentation and head-of-line blocking change bandwidth, latency and loss behaviour. This profile does not imitate HTTP, bypass endpoint blocks or promise connectivity.

## Laboratory lifecycle and dispatch

The loopback pair driver gives each handshake at most 64 turns and four seconds measured on a monotonic clock. It services OpenSSL DTLS timers during setup. Tests cover loss of the initial flight and a shorter caller deadline. The split-process scale benchmark retains its own handshake loop.

A lab controller provisions an expected leaf certificate for each Linux receiver admission. The receiver checks the authenticated server endpoint against that certificate and takes ownership of its socket. A worker accepts a replacement only for a current handle with matching local and peer certificates, role and cipher. The original route, profile and lease deadline remain in force. Successful replacement increments the generation and closes the old owned socket. A rejected candidate leaves a valid original session in place. The low-level worker can still borrow endpoints in other harnesses and relies on the caller to authorise initial admission.

The receiver uses level-triggered epoll with a maximum of 32 ready descriptors per turn and one record per descriptor. A registration serial rejects stale events. The loop services at most 128 expiry checks every ten milliseconds when driven continuously. Every use independently checks the lease. Inbound aggregates must respect the lease's packet limit. Nonzero padding requires a permitted profile and a multiple of 128 total bytes. The stream profile permits a single member without padding.

## Exit profiles and authenticated replacement

The existing exit offers exactly `fortiswire/exit/1` (17 bytes, length prefix 0x11). The opt-in dual-stack exit offers exactly `fortiswire/exit/2` (also 17 bytes). Version 2 retains the eight-byte pooled control record, a single unpadded member per data record and the same protected role, pin, slot and sequence checks. Its transport remains DTLS over IPv4. Mixed offers fail negotiation. No fallback is permitted.

Version 2 accepts the version 1 IPv4 subset. An IPv6 member has version 6, a nonzero hop limit, a matching payload length, and a total size of 48 through 1,420 bytes. The client address is `fd46:5700:<slot>::1` where the slot is a hexadecimal hextet from 0x01 through 0x20. Reverse direction swaps source and destination checks. The gateway configures `::2` in the corresponding /64. Remote addresses are restricted to 2000::/3 with exclusions for 2001::/23, 2001:db8::/32, 2002::/16 and 3fff::/20. See the [IANA IPv6 special-purpose registry](https://www.iana.org/assignments/iana-ipv6-special-registry/iana-ipv6-special-registry.xhtml). Route validation is a first filter. Each deployment also needs tenant and uplink firewall policy.

Allowed upper-layer headers are TCP with a valid header length, UDP with a matching length and nonzero checksum field, and ICMPv6 echo request or reply with code zero. The endpoint stack verifies transport checksums. Fragments and extension headers are rejected. This restricted subset does not support general ICMPv6 errors or dynamic path MTU discovery. The IPv6 address format is for the isolated lab.

A shared gateway may admit one candidate alongside an existing association. A new UDP source port selects a fresh DTLS connection. There is no new network control opcode. Both associations must independently authenticate the same provisioned slot. The server continues to advertise the pinned phase until the candidate presents an authenticated grant and the adapter is available. The gateway changes the sole data owner before processing the next readiness snapshot. No queued ciphertext or replay window transfers to the successor. The client's local H command relinquishes adapter ownership without sending an encrypted close. H is acknowledged locally before the successor receives G. A short pause or loss remains possible. A rejected candidate must never take the old adapter.

<a id="isolated-aegis-128l-experiment"></a>
## Standalone AEGIS-128L default

The standalone fixed-route worker enables this offer by default. The Node OS kernel requires this cipher and accepts a single inner packet per record. The managed internet gateway and Flutter exit profiles have separate negotiation and routing rules.

The `FW_AEGIS_LOOPBACK` build checks both addresses of a connected nonblocking IPv4 UDP socket for 127.0.0.1 before the endpoint handshake. Run `sh vpn/tests/aegis.sh` from Node. The [test](../../vpn/tests/aegis.cpp) and [implementation](../../vpn/include/aegis_lab.hpp) use libaegis 0.9.1 pinned by commit. Never set this flag for a gateway or app release. There is no assigned DTLS 1.2 AEGIS suite here. The [IETF proposal](https://datatracker.ietf.org/doc/draft-denis-tls-aegis/) describes a different construction for newer protocols.

* **Negotiation.** Use the existing exact ALPN and DTLS 1.2 mutual certificate checks. Automatically configured standalone peers with known AES instructions (also OS-enabled AVX on x86) offer private extension 0xff71 with bytes 46 57 4c 01. Echo only that exact value in ServerHello. Reject unexpected versions. Finished authenticates the negotiation. An absent offer or echo retains regular DTLS records. Never retry a failed handshake with a weaker policy. Verify existing certificate pins before forwarding user packets.
* **Keys.** Require Extended Master Secret, a fresh handshake and successful [OpenSSL export](https://docs.openssl.org/3.6/man3/SSL_export_keying_material/) with label `EXPORTER-FortisWire-loopback-AEGIS-128L-v1` and context equal to the length-prefixed ALPN offer. The 64 output bytes are four successive 16-byte fields for client write key, client nonce base, server write key and server nonce base. Replace the last four nonce bytes with the direction's big-endian record counter. Keep the original session lifetime and 2^20 record cap. Start from zero only with fresh keys.
* **Records.** Each application datagram contains marker 0xe1, a four-byte big-endian counter, 1–1435 ciphertext bytes and a 16-byte tag. Authenticate all five header bytes as associated data. Each direction has an independent 64-record replay window. Advance it only after verification. Ignore duplicates, stale counters and invalid lengths. Never deliver DTLS application data after selecting this mode. Handle DTLS handshake retransmissions until the peer proves key possession with its first authenticated record.
* **Boundaries.** The local test controller reports L for AEGIS data independently of the handshake cipher. Shipping binaries omit the extension and record code. This experiment does not qualify shared gateway roaming, UDP offloads, loss recovery, cross-implementation interoperability, device energy use or deployment security. Require independent cryptographic and protocol review before considering any wider use.


### Direct London UDP qualification profile

A separate test binary defines `FW_AEGIS_LONDON` and `FW_REQUIRE_AEGIS` together. Combining it with loopback mode or omitting strict negotiation is a build error. The client checks the connected peer and the gateway checks its local address against 138.68.172.190 UDP 41212. Only the IPv4 internet profile is permitted. The exporter label is `EXPORTER-FortisWire-London-test-AEGIS-128L-v1`. Both peers must negotiate the extension and authenticate with disposable credentials. The gateway pins a single client and leases slot 11 (192.0.2.12). The Android debug fixture binds the London scope and endpoint to the enrolled device. The local controller emits L only for an active AEGIS data session. No production suite list changes.
