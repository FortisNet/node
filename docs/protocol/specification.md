# Fortis lab datagram v1

Experimental, private test endpoints only. No WireGuard interoperability or public listener. This specifies an application protocol inside an existing secure datagram transport. It does not specify a new cipher.

## Association

One connected IPv4 UDP pair per session with ephemeral ports and loopback addresses. OpenSSL [DTLS 1.2](https://www.rfc-editor.org/rfc/rfc6347) with mutual X.509 authentication against an ephemeral test CA, expected DNS identities server.test and client.test, ephemeral ECDH, ECDSA P-256 credentials and one preselected AEAD. AES128-GCM-SHA256, AES256-GCM-SHA384 and [ChaCha20-Poly1305](https://www.rfc-editor.org/rfc/rfc7905) suites retain full tags. No renegotiation, ticket resumption, early data, opportunistic downgrade or application data before both Finished messages. No password on the wire. The client and server must agree on the suite. A mismatch terminates setup.

The transport owns record numbers, nonces, replay checks and traffic secrets. Its visible epoch and sequence are not duplicated in the inner record. No change to the established key schedule, no custom header protection and no traffic-secret export. One worker exclusively owns each association. Limit a lab association to 2^20 successful application sends per direction or five minutes, whichever comes first. Retire on fatal error, rebind or exhaustion. Replace via a fresh authenticated association without moving replay state, accepting old keys or extending lease authority. This is a conservative lab cutoff, not a validated operational key lifetime. Production must also bound failed authentications, total blocks, rate and lifetime under independent review.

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

The lab outer IPv4 MTU is 1,500. Reserve 28 IP/UDP bytes and at most 37 DTLS application bytes (13 header, 8 explicit AES-GCM bytes and 16 tag). Cap plaintext at 1,435 and at the negotiated data MTU if smaller. Zero-filled padding rounds up to a chosen boundary only when the result fits. No application fragmentation. Split groups before exceeding budget. Packet descriptors never cross peers. No waiting for a larger batch. A lost record loses all members.

| Profile | Backend | Aggregation | Length policy |
|---|---|---|---|
| Ultra Performance | DTLS | up to 16 ready packets | none |
| Balanced | DTLS | up to 4 ready packets | none |
| Enhanced Privacy | DTLS | up to 4 ready packets | optional 128-byte buckets |
| Restricted Network Connectivity | reserved for reviewed QUIC or TLS adapter | unavailable | fail closed |

Profile choice is local and independent of authentication. Low latency uses one packet, throughput drains the largest ready prefix, energy mode must be evaluated on real clients before recommending settings. No dummy traffic. Interoperable transport negotiation, dynamic PMTU, roaming, IPv6 and congestion control require further design. See the [threat model](../security/threat-model.md).
