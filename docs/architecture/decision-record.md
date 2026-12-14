# First reversible experiment

Small and near-MTU UDP packets took similar wall time in the [baseline](../benchmarks/udp.csv). This points to per-datagram costs. Test mmsg separately before changing wire semantics. The Go reference includes queues and crypto, so subtraction would not identify cipher cost.

| Approach | Decision |
|---|---|
| A • tune native WireGuard | Isolated benchmark control. Requires controlled host and matched clients. |
| B • ordinary C++ sockets | Chosen for repeatable measurements and explicit bounds. One worker owns each fixed connected pair. |
| C • bypass | Defer. No evidence of physical NIC saturation or available dedicated queues. |
| D • new kernel module | Defer. Increases fault impact and review costs. |
| E • established record layer | Combine with B. Use OpenSSL DTLS 1.2 on loopback because the lab library supports UDP, mutual certificate authentication and AEAD. Assess DTLS 1.3 or QUIC before deployment. |

Separate record framing from transport, peer policy and allocation. Only the lab harness has sockets. Cryptographic algorithms are selected before session creation. Do not change existing host services or require client migration.
