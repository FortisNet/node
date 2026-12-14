# VPN decisions

- Separate the explicitly provisioned point link by ALPN. Permit Flutter Debug to request lifecycle changes through a private socket. Route only between two Linux test peers.

- Require an explicit access policy for shared session registration and renewal. Restrict the permissive policy to the native desktop debug fixture. Keep certificate and lease checks independent.
- Keep experiments outside the node build and release graph. Local synthetic packets only.
- [Select connected UDP and an established record layer](docs/architecture/decision-record.md).
- Remove the old peer API and provisioning client. Retain WireGuard solely in the disposable benchmark control and regression checks. Use the same generic TUN and UDP kernel capabilities for FortisWire.
- Use C++20 value types, borrowed spans and one credential context per owner. Separate the codec, pool, Linux mmsg adapter, authentication adapter, worker/lease store and synthetic packet source. The codec has no networking or OpenSSL dependency. Local generations prevent stale callbacks from reaching recycled sessions.
- No custom key exchange, nonce encoding, cipher, reduced tags or unauthenticated fallback. OpenSSL owns replay, certificate verification and record protection. Lab identity uses a temporary CA, DTLS 1.2 with explicit suites, or opt-in TLS 1.3. The latter introduces TCP head-of-line blocking and needs WAN trials. No tickets or renegotiation.
- Prefer at most four already available packets for mixed traffic, separately switchable padding, no wait to form a group. A 16-member maximum is experimental. Linux mmsg and aggregation solve different problems. The former has no effect on the latter's wire format.
- Raw relay and unencrypted framing exist in a separate measurement executable. Production services and build graph remain unchanged. Internet exit, VPN credential provisioning and NAT remain off-limits for the lab.
- Use compact DTLS buffers by default in the lab. Cap outbound fragments at the existing 1,500-byte link limit and attempt buffer release once on handshake completion with OpenSSL 3.5+. Preserve full receive scratch and the existing worker-owned shared buffers. Retain the library control for [comparisons](docs/benchmarks/scale/README.md).
- Use bounded level-triggered epoll for the Linux receiver experiment. Keep the dense poll reference because the [measured crossover](docs/benchmarks/lifecycle/summary.md) depends on workload. Require provisioned leaf certificates for this receiver. Match both certificates, role and cipher on renewal, preserve lease authority and invalidate retired handles. Keep initial admission outside the packet path.
- Name the datagram lab FortisWire v1. Require explicit ALPN and peer certificates. Keep the tunnel executable independent of the optional HTTP node build. Preserve existing production enrollment until a reviewed replacement and rollback exist. See the [retirement plan](docs/deployment/fortiswire.md).
- Prefer one adaptive queue for efficiency experiments and two for high multi-flow load. Keep affinity optional, sparse defaults intact and UDP segmentation isolated pending transport integration. [Tradeoffs](docs/benchmarks/queues/README.md).

Keep [encrypted UDP segmentation](docs/benchmarks/udp-live/README.md) opt-in for uniform bursts. Prefer adaptive batching for mixed traffic. No kernel patch or WireGuard dependency was added.

The [automatic lab default](docs/FortisWire.md) supersedes the earlier opt-in recommendation for uniform bursts. Defer BIO installation until promotion, keep GRO enabled once selected and release buffers on idle. Use --batch for controlled comparisons. Keep fixed cipher policy and OS scheduling.
