# WireGuard reference

[Protocol](https://www.wireguard.com/protocol/) · [paper](https://www.wireguard.com/papers/wireguard.pdf) · [Noise](https://noiseprotocol.org/noise.html) · [pinned Linux and Go sources](sources.md).

Linux wg_xmit selects a peer via allowed IPs and stages skbs. The send path allocates counters, pads subject to MTU and encrypts with ChaCha20-Poly1305. Transport overhead is 4 bytes type/reserved, 4 receiver index, 8 counter and 16 tag plus optional alignment and outer IP/UDP. An IPv4 path thus costs at least 60 bytes. Receiver indices identify keypairs without searching all peers.

The Noise IK family uses static identity keys and ephemeral DH. Cookie validation limits expensive handshake work under load. Session installation, rekey timers and expiring old keypairs bound overlap. Linux already combines per-device cryptographic work with per-peer ordering. After authenticated decryption, counter_validate enforces the sliding window. Allowed-source validation binds inner IP to peer. Roaming relies on authenticated endpoint updates. Preserve these invariants even if the lab transport does not support roaming. Separate timers, queues, key ownership and peer lifetimes. Destroy queued references before recycling a slot.

Native Linux remains the reference. A Go benchmark cannot stand in for a kernel throughput test. Compare stock and tuned variants with identical leases, forwarding policy, MTU, bidirectional flow distribution and CPU budget. Change queue mapping, affinity, offloads and MTU one at a time. No kernel source was incorporated.
