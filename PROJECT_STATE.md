# VPN engineering log

- [Pooled point links](vpn/point/README.md#concurrent-clients) • Two clients can use distinct pinned sessions with server-assigned addresses. The lab reserves one UDP port per device.
- [Native Linux supervisor](vpn/point/README.md#native-linux-server) • One configured client can reconnect on a new UDP port. The Node OS gateway test exercises translation to a private test backend. Internet exit and production service startup remain disabled.
- [Point link](vpn/point/README.md) • A Flutter dashboard drives private DNS and real TUN connectivity between Linux containers. Desktop traffic is unaffected.

- Shared destination routing passed [10,000 loopback associations](docs/benchmarks/shared/README.md). Flutter Debug accepts arbitrary sample keys for offline simulation. Release omits the hook.
- [Qualification status](docs/security/fortiswire-qualification.md) • Native peer routes retired, standalone codec extracted, desktop diagnostic linked, current worker measured and same-host renewal tested under bidirectional traffic. No live service is enabled.
- Discovery • node baseline 232b631. [Architecture and local environment](docs/architecture/current-system.md). Target server assessment pending. The existing production service remains the reference.
- Research • [source ledger](docs/research/sources.md), VPP, Tailscale, Linux, crypto and [threat model](docs/security/threat-model.md) recorded. Device-specific offloads and licensing review remain open.
- Local baseline and architecture decision recorded. Native forwarding and capacity are open.
- Packet pool, Linux mmsg and EVP trials run. Hardware job queues and native offload comparisons remain open.
- TUN integration • verified two disposable Linux devices with the same synthetic UDP workload as kernel WireGuard. The lab exclusively uses IPv4. The first run encountered IPv6 discovery and rejected it. Disabled IPv6 on newly created interfaces only inside the disposable namespace. No external routing, NAT or OS modifications.

## Handoff • 13 December 2026

Branch vpn, based on node develop 232b631. Everything under [vpn](vpn/README.md) builds independently. No changes to the node program, Node OS checkout, Flutter app or production configuration. Follow [TASKS](TASKS.md) in order. The [source ledger](docs/research/sources.md) pins external code. See [decisions](DECISIONS.md), [measurements](BENCHMARKS.md) and [risks](RISKS.md).

| Master phases | Evidence and status |
|---|---|
| 0–3 • discovery through selection | Local evidence and [decision](docs/architecture/decision-record.md) recorded. Remote hardware, kernel tuning, independent saturation and WAN baseline pending. |
| 4–7 • packet processing | Fixed pools, vector descriptors, bounded retryable mmsg batches, adaptive drain and isolated cipher measurements exercised. GSO/GRO, crypto job batching and device offloads remain research. |
| 8–10 • protocol and aggregation | [Draft](docs/protocol/specification.md), C++ codec, OpenSSL datagrams, optional TLS stream, explicit lease binding, generation checks, bounded expiration, one-record fairness, opportunistic aggregation and padding implemented for local tests. Fresh association required on renewal. No independent sign-off. |
| 11–12 • multicore and forwarding | One owner per worker, separate credential contexts, concurrent churn, connected pairs, kernel WireGuard and bidirectional TUN TCP/UDP exercised in isolation. Existing production policy and NAT left untouched. No public routing, multitenant scheduler or roaming. |
| 13–14 • advanced networking and clients | Bypass deferred. Linux TUN and macOS native transport tests exist. [Platform plan](docs/deployment/vpn-lab.md) pending implementation and device tests. |
| 15–16 • assurance and deployment | [Test commands](vpn/README.md), fuzzing, sanitizer runs, stress, preliminary security assessment and rollback plan exist. Multi-day soak, review, staging, sign-off and deployment remain open. |
| Part XXIV | [Threat model](docs/security/threat-model.md), [privacy evidence](docs/research/privacy.md) and four lab profiles. No proprietary header masking or linkability guarantees. QUIC and device energy need dedicated work. |

## How to continue

Use git status before editing. Keep cold credentials, control-plane access and packet work separate. Do not use test identity material for real users. Pin a fresh revision per experiment, change one variable, preserve unsuccessful measurements and update all five project records. No test result grants production authority.

## Verification at 209180a

Linux test, ASan/UBSan, three TSan runs, 100,000 libFuzzer inputs, native macOS checks, Linux TCP TUN transfer (1 MiB each way), six-mode TUN workload and component suite passed. [Confirmation data](docs/benchmarks/209180a/). Tests include invalid identities, incompatible carrier, malformed stream prefix and split reads. The 80,000-session stress run predates the stream adapter. Kernel WireGuard tests ran separately. No production or customer traffic was used.

## Matched kernel comparison

[Comparison](docs/benchmarks/matched/README.md) on the vpn branch with the node code at 2c85cca and benchmark harness ce4a8d3. The main and size groups ran before adding the equal-rate train group. 25,765,710 timed packets passed application delivery checks. A pilot timeout, CPU sampling limits and RAM attribution are described in the [method](docs/benchmarks/matched/method.md). No live configuration or protocol changes. Next validation requires independent staging endpoints.

## Session scale

Buffer policy 10acb6e and harness 2df74f6. [Three trials per mode and size](docs/benchmarks/scale/README.md) passed through 10,000 connected peers. Linux unit and integration tests, ASan/UBSan, three TSan stress runs, macOS tests and report tests passed. Additional ASan/UBSan checks exercised pinned OpenSSL with transport, worker and both 100-peer modes. The library itself was uninstrumented. Separate physical host testing awaits named staging hosts and traffic ceilings.

## Lifecycle milestone

[Reproduction, evidence and outstanding gates](docs/benchmarks/lifecycle/README.md). cefa40d adds socket ownership and renewal, 9f6145e drives DTLS setup timers, bc44cff adds certificate-bound epoll dispatch, 26279e8 measures it and 961b8a8 checks TCP continuity. Three churn runs returned to baseline descriptor counts. A separate stress run covered 80,000 sequential associations across four owners. The lab remains isolated. Release and deployment are blocked.

## FortisWire v1

[Standalone lab and retirement plan](docs/deployment/fortiswire.md). 4db4079 adds two executable roles and required ALPN. 5f45933 adds a separate native node profile. 814ca6d requires supervisor approval after both peer checks. Linux tests, ASan/UBSan, TSan, macOS tests, TCP continuity, native profile comparison and three final package trials passed. The default application and Node OS retain compatibility. No deployment or client migration.

## Linux queue experiments

4cbc293 adds adaptive processing, multi-queue fixtures and CPU placement. 5b02346 measures segmented UDP independently. [Results](docs/benchmarks/queues/README.md) cover 144 packaged measurements and 81 socket cases. Default and adaptive startup, rejection, TUN TCP, UDP matrix, unit and ASan/UBSan checks passed. Additional instrumented runs covered the adaptive two-queue pinned path and UDP segmentation. No live network, kernel or production configuration changed.

48438ca adds optional encrypted UDP segmentation. Packaged identity checks, ordinary and ASan/UBSan suites, and an instrumented two-queue trial linked to pinned OpenSSL passed. [Measurements](docs/benchmarks/udp-live/README.md) cover 5,996,544 timed inner packets.

[FortisWire v1](docs/FortisWire.md) now defaults to automatic processing in the Linux lab. f5523f0 adds lazy segmentation, group replacement and dated local activation. Packaged mode checks, forced worker loss, expiry, normal tests and ASan/UBSan passed. The two-queue instrumented trial used uninstrumented static OpenSSL libraries.
