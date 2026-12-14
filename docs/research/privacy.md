# Privacy versus cost

See the [observer model, session IDs and upstream comparisons](../security/threat-model.md), [source ledger](sources.md) and [wire specification](../protocol/specification.md). These results concern self-generated local records only.

## Observer experiment

[Capture tool](../../vpn/bench/privacy.cpp) sends 64 shuffled, balanced 64-byte or 96-byte synthetic IPv4 packets in each of 64 fresh associations per mode. It peeks at the receiving UDP socket before decryption. [Compressed data](../benchmarks/final/synthetic.csv.gz) contains sizes, timing, trial labels, type and session index only. No customer traffic or keys. A [nearest-median test](../../vpn/bench/classify.py) fits separate one-feature rules on the first 32 associations and tests on the last 32. A positive means the larger packet. Ties predict small. [Results](../benchmarks/final/privacy.json) include confusion matrices in TN, FP, FN, TP order.

| Feature | Unpadded accuracy | Bucket accuracy | Bucket false positive | Bucket false negative |
|---|---:|---:|---:|---:|
| UDP payload length | 100% | 50% | 0% | 100% |
| Record type | 50% | 50% | 0% | 100% |
| Local send to peek time | 50% | 50% | 0% | 100% |

Unpadded UDP payloads were 107 and 139 bytes. Rounding the protected plaintext up to 128 bytes yields 165 UDP bytes in both cases. The classifier always predicted small on equal lengths. At 80 mean inner bytes, average IPv4 outer traffic rose from 151 to 193 bytes per packet, a 27.8% increase. Fresh handshake medians were 747 and 742 µs on this host. Reconnection uses another complete handshake. No WAN or loss recovery is included.

In the separate mixed-size encrypted loopback matrix, balanced grouping cost 1.065 outer bytes per inner byte. Adding buckets raised it to 1.117. Median inner throughput changed from 4.95 to 4.91 Gb/s and CPU cores/Gb/s from 0.202 to 0.203. There is insufficient evidence that the small CPU difference is reproducible. No battery estimate. Avoid mandatory padding.

These labels do not test protocol identification against ordinary traffic. A true observer also sees DTLS structure, bursts, interarrival times and correlated addresses. Local timings include application work. Earlier timing medians gave slightly different results. No probing, filter bypass test, guarantee of concealment or real-world false-positive estimate follows from these samples.

## Cryptographic review boundaries

The lab protects version, count, per-packet length, inner headers, contents and padding in the existing AEAD plaintext. The UDP tuple selects the connected association in constant local work. Record types, epoch, sequence, ciphertext size and handshake metadata remain visible. There is no bespoke mask or recipient key search. Rotating the internal slot generation prevents stale local references but provides no observer unlinkability. For the externally visible alternatives and collision math see the threat model.

Authentication credentials are disposable ECDSA keys. A password is neither a session key nor a packet counter. Ephemeral ECDH and the DTLS key schedule derive directional traffic secrets. The library owns explicit and implicit nonce material. Never restore a traffic key with a reset sequence, truncate tags, expose plaintext on failure or update replay state before authentication. Fresh associations replace old ones. The lab issues no resumption tokens and introduces no separate header-protection key. [DTLS 1.3](https://www.rfc-editor.org/rfc/rfc9147) and QUIC are candidates for reducing exposed transport metadata using standard mechanisms. Protocol selection needs interop, loss, memory, legal and independent cryptographic review. No experimental cryptographic deployment.
