# VPN risks

- The point link trusts its controller and uses static test pins. It lacks remote issuance, revocation, roaming and automatic renewal. The host has no default-route or DNS protection.

- The test key grants no network authority. The Linux fixture relies on trusted key-to-lease and certificate assignments. Distinct production identities, sustained load and dynamic route reassignment need separate tests.
- Local handover depends on a shared supervisor, matching counters and bounded TUN queues. Packet loss can abort renewal. The codec diagnostic cannot prove peer identity or tunnel connectivity. Independent review remains open.
- No experimental deployment, customer traffic, live routing, NIC, reboot, firewall or kernel changes without explicit approval. Require independent security review before use.
- ThreadSanitizer reported concurrent ASN1_STRING_cmp / ASN1_STRING_set during concurrent handshakes with a shared credential context (8f28bb1). System libcrypto is uninstrumented. Moved contexts inside each worker to avoid shared certificate state. Three unsuppressed TSan runs of 128 handshakes and 131,072 records passed after isolation. Independent review remains required.

| Concern | Control and evidence | Residual risk |
|---|---|---|
| Credential impersonation | Disposable CA, both peers checked by name, wrong identities rejected | Shared test identities do not bind a customer or operator lease. DTLS handshake identity is visible. |
| Forgery, replay and reordering | Full AEAD, mutation, duplicate, old-session and reorder tests in transport.cpp | Require independent audit of failed-authentication limits, key transitions, clock, loss, certificate lifecycle and denial of service. |
| State and overload | Fixed pools, local generation handles, bounded turns and expiry sweep. Oversize and bad packet tests. | A production event loop must actually schedule sweeps and enforce socket, CPU and pre-auth caps. OpenSSL allocates per association. No public listener. |
| Misrouting | Strict source/destination and IP/transport framing. TUN integration in one disposable namespace. | No tenant firewall, NAT, DNS leak or mobile kill-switch validation. Datagram loss affects all members. Stream stalls couple flows. |
| Fingerprinting | Synthetic classifier and bandwidth report | Outer protocols and traffic patterns remain visible. No proof of censorship resistance. |
| Measurement bias | Raw trials, warmups, quantiles, separate kernel numbers | Short local tests, same CPU for both endpoints, no production NIC or CPU/power counters. |
| Test keys | Temporary directories, generated at run time, no customer secrets | Local test credentials are files, unsuitable for a real device. Only use isolated machines. |
- Guest CPU tick accounting undercounts short periodic work. In the matched test, the evenly paced Fortis result fell below process CPU. Use the separate long-train check as a directional estimate. Cgroup memory is a whole-container measurement, not a total of all kernel peer allocations.

## Scale limits

One connected UDP socket per peer consumes descriptors and local ports. [10,000 sessions](docs/benchmarks/scale/README.md) used 20,000 loopback ports across the two roles. The test reuses identities and runs in fixed order. Unique credentials, adversarial churn, socket queues under loss, long idle intervals and memory peaks remain unmeasured. Avoid extrapolating a production client limit.

The [receiver tests](docs/benchmarks/lifecycle/README.md) use connected loopback sockets and pre-authorised identities. They do not solve public admission, distributed handover or revocation. One socket per endpoint still limits capacity. Busy readiness sets can regress CPU efficiency. The one-minute idle test does not establish long-term stability or NAT survival.

FortisWire v1 intentionally rejects unversioned lab peers. ALPN makes the protocol name visible. The standalone test supervisor controls both sides of a local handover from authenticated to active. It cannot coordinate independent remote hosts. The optional HTTP node build omits legacy revocation and must never be substituted on a host with live WireGuard leases.

The multi-queue supervisor creates independent associations in one VM. Worker loss, ordering during queue changes and synchronized lease revocation across hosts remain open. GRO requires explicit datagram boundary recovery. Kernel crypto acceleration and physical NIC offload were not measured.

[UDP segmentation](docs/benchmarks/udp-live/README.md) reserves about 110 KiB per enabled worker and raised mixed two-queue burst p99. NIC behavior and sustained loss remain untested.

[Automatic mode](docs/benchmarks/adaptive/README.md) raised one-queue mixed burst p99 from 145.250 to 176.334 µs. GRO deactivation with queued traffic broke delivery in a transition test. Keep it enabled until teardown. Drained group replacement cannot establish continuous availability or atomic cutover.
