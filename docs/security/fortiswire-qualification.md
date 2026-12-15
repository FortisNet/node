# FortisWire qualification

**Release blocked.** The supervised loopback worker, portable record library, disposable guest and desktop diagnostic are development artifacts. No production listener, remote enrollment or exit service is enabled.

## Evidence by priority

| Work | Checks implemented | Remaining evidence |
|---|---|---|
| Retire legacy integration | [Six route probes](../../tests/retired_routes_test.py), generated contract checks, Node OS driver checks, desktop input removal | Verify exact signed binaries in the candidate image |
| Portable core | [CMake project](../../vpn/fortiswire/README.md), C ABI, C++ templates, codec self-test | Cross-platform ABI matrix and platform packaging |
| Packet and session ownership | [10,000 routed sessions](../benchmarks/shared/README.md), per-owner bounded buffers, expiring generation handles, [worker tests](../../vpn/tests/worker.cpp), on-demand transmit pool | Realistic memory profiles under simultaneous active and idle sessions |
| Mixed traffic | Shape classification during admission, [current worker comparison](../benchmarks/worker/README.md) | Paired mixed duplex comparison against batch-only control and previous commit on dedicated machines |
| DTLS suites | [Hardware matrix and integration results](../benchmarks/hardware/README.md) for AES-128-GCM and ChaCha20-Poly1305, [Flutter Android cloud checks](../benchmarks/duplex/android.md) | Physical devices without AES acceleration, battery use and cross-host performance |
| Renewal | [Group tests](../../vpn/tests/group.cpp) for ordered queued packets, bidirectional traffic during replacement, channel loss and lease expiry | Independent remote authorities, revocation, replay and sustained loss under churn |
| Native listener | [Two simultaneous clients](../../vpn/point/README.md#concurrent-clients), pin rejection, address isolation, reconnect, active shutdown and TUN cleanup | Stateless address validation, shared-port admission and load tests at capacity, identity provisioning and revocation |
| OS and desktop | Disposable guest TUN, Flutter diagnostics, [private Linux link](../../vpn/point/README.md), TCP echo, DNS, peer loss and disconnect | Actual device adapters, secure storage, route and DNS leak tests, disconnect recovery |
| Comparisons | Validated 42-trial local sample set with native WireGuard control | Repeat across hosts with at least one additional established implementation and long soak |
| Independent review | Reproducible local checks and [threat model](threat-model.md) | Independent implementation and protocol reviews, closure of findings and approval by release owners |

## Local checks

Run `sh vpn/qualify.sh` from the Node checkout on a disposable Docker machine with the [lab prerequisites](../../vpn/README.md), cached toolchain images, Node build inputs and OpenSSL archive. It builds a fresh worker, verifies the package manifest, runs the tests, and revalidates recorded measurements. It does not repeat throughput trials. Pass the path to a fresh paired CSV as the sole argument to evaluate a new candidate. The caller must separately verify that the measurements belong to that exact binary. The [ARM64 duplex runs](../benchmarks/duplex/README.md) require a matching worker SHA-256. Both runs pass the 1% throughput budget. CPU per packet rose in duplex, and two-queue tail latency needs further measurement. The [previous build](../benchmarks/shared/README.md#mixed-traffic-qualification) missed one case. Use fresh measurements on other architectures. Capture stdout, stderr, Git revisions, toolchain image digests and the candidate hashes. No lab key material belongs in the review bundle.

Run the sibling Node OS guest check separately. For Flutter, build macOS debug and run tests with `FORTISWIRE_TEST_LIBRARY` pointing at the absolute path of the embedded library. Verify the app still reports preview status and handles a missing library.

## Independent review handoff

1. Bind all evidence to source revisions, dependency versions, binary hashes and platform. Review [framing and cryptographic boundaries](../FortisWire.md), certificate lifecycle, replay handling, routing, resource exhaustion, lease failure and privilege separation. Record reviewer identity, scope, findings, severity, remediation commits and independent retest results.
2. Follow the [staging plan](../deployment/vpn-lab.md) on approved isolated hosts. Preserve raw counters, workload schedules and failures. Report generator costs separately. Establish deployment-specific throughput, tail latency, memory, loss and recovery budgets before testing.
3. Require the reviewed build to pass the complete device, provider, failure and rollback matrix. Keep the release blocked on missing evidence, unresolved high-impact findings, absent owner approval or changed unreviewed binaries. Local scripts have no release authority.

## Shared gateway evidence, 14 December 2026

The [Linux handover case](../../vpn/point/handover_check.py) uses an existing TCP socket, rejected leaf and two fresh grants. The [dual-stack case](../../vpn/point/dual_check.py) verifies IPv6 on the kernel route. A separate Node OS test forwards packets between two internal bridges. Public IPv6 egress, external roaming and physical mobile platforms remain unqualified.

Reproduce the supervised worker tests from the [current measurements](../benchmarks/handover/README.md). The loaded repeat missed the 1% limit. Both isolated runs passed. Record the concurrent workload and retain the failing sample. Qualification on dedicated provider hardware, sustained concurrent load, automatic service recovery, signing and independent review remain release blockers.

### Additional release evidence

The [Android and gateway report](../benchmarks/mobile-dual/README.md) covers continuous IPv6 TCP during planned renewal, a stalled adapter broker, admission across all 32 reserved slots, repeated device disconnects and resource samples. The automated tests use an isolated destination and disposable credentials. They cannot qualify an internet IPv6 service or a signed mobile client. The Android ARM64 emulator retained an open TCP connection during renewal under both AES-128-GCM and ChaCha20-Poly1305. The local debug client uses Keystore signing. No physical hardware isolation was attested. Repeat on both cipher profiles with physical devices and network changes.

The two-slot shared gateway now has separate abrupt worker and broker failure tests. The [pool harness](../../vpn/point/pool-test.sh) restarts the daemon explicitly. Releasing the network resources, rechecking a suspension and authenticating again after restart do not guarantee uptime. Before release, qualify the real service manager, restart limits, persistence across host reboots and failure containment under load.

The [AEGIS engineering review](aegis-review.md) records the strict emulator checks and outstanding release gates.


## Built-in kernel path, 15 December 2026

The driver is built into the x86-64 VM kernel by default. Availability of its restricted loopback interface does not qualify a public service. Release remains blocked. The [ARM64 research guest](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/tools/fortiswire/kernel-lab) can install two independently authenticated loopback sessions. Generic KASAN and UBSAN boots passed the two-lease check, malformed datagram and duplex teardown check, and three burst workloads. The [native performance study](../../papers/matrix/README.md#native-arm64-three-way-comparison) excludes sanitizer timings. The x86-64 diagnostic also passed disabled and missing-AES boots, tamper, replay and interoperation in both execution orders.

Before considering any release, require an independent reviewer to examine the control ABI, session ownership after partial installation, expiry during suspend, zeroisation after failure and shutdown, replay state, key exhaustion, SIMD state and concurrent device removal. Review must include the production policy and credential lifecycle once implemented. The guest accepts only its own privileged init. Keep test identities outside release packages. The fixed routes and one-shot slots preclude using this interface for a public gateway.

Require a new qualification run for a managed kernel gateway with real TCP and IPv6 traffic, revocation, live rotation, roaming, DNS and leak protection. Compare authenticated Flutter devices on real networks, including a failed switch, during a long soak. Retain per-build throughput, memory, tail latency, loss and recovery measurements. The userspace adapter tests cannot satisfy these gates.
