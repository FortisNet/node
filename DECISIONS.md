# VPN decisions

- Keep experiments outside the node build and release graph. Local synthetic packets only.
- [Select connected UDP and an established record layer](docs/architecture/decision-record.md).
- WireGuard remains the supported production path. Use current device-policy boundaries as constraints on future integration. Do not modify the kernel or NIC based on a VM microbenchmark.
- Use C++20 value types, borrowed spans and one credential context per owner. Separate the codec, pool, Linux mmsg adapter, authentication adapter, worker/lease store and synthetic packet source. The codec has no networking or OpenSSL dependency. Local generations prevent stale callbacks from reaching recycled sessions.
- No custom key exchange, nonce encoding, cipher, reduced tags or unauthenticated fallback. OpenSSL owns replay, certificate verification and record protection. Lab identity uses a temporary CA, DTLS 1.2 with explicit suites, or opt-in TLS 1.3. The latter introduces TCP head-of-line blocking and needs WAN trials. No tickets or renegotiation.
- Prefer at most four already available packets for mixed traffic, separately switchable padding, no wait to form a group. A 16-member maximum is experimental. Linux mmsg and aggregation solve different problems. The former has no effect on the latter's wire format.
- Raw relay and unencrypted framing exist in a separate measurement executable. Production services and build graph remain unchanged. Internet exit, VPN credential provisioning and NAT remain off-limits for the lab.
- Use compact DTLS buffers by default in the lab. Cap outbound fragments at the existing 1,500-byte link limit and attempt buffer release once on handshake completion with OpenSSL 3.5+. Preserve full receive scratch and the existing worker-owned shared buffers. Retain the library control for [comparisons](docs/benchmarks/scale/README.md).
