# FortisWire engineering guide for agents

Use this guide to choose the right code path, preserve its security properties and verify a change. The [protocol manual](FortisWire.md) describes the implementation in detail. The [wire specification](protocol/specification.md), [threat model](security/threat-model.md) and [release checklist](security/fortiswire-qualification.md) cover compatibility, risks and evidence.

**Status on 14 December 2026.** FortisWire is a development VPN. The Android debug app routed selected internet traffic through a dedicated Node OS test gateway using both supported ciphers. The local shared gateway retained a Linux TCP stream through two replacements. Android retained one TCP stream across scheduled refresh on the isolated dual-stack profile. The stock Node OS image starts no FortisWire gateway. Production enrollment, seamless long sessions, general internet routing, physical-device testing and independent review are open.

**Two distinctions matter on nearly every task.**

- The fast Linux benchmark worker batches packets. The Flutter Android exit sends one packet per record. Performance claims must name the path tested.
- The desktop debug preview accepts test keys for simulation. That callback grants no network access. The real Android connection requires provisioned certificates, a valid peer pin and mutual approval.

Managed gateways accept one to four literal IPv4 sources or the explicit token `roam` per device slot. Keep the [Node OS firewall policy](../../node-os/tools/fortiswire/gateway_policy.py) and [gateway parser](../vpn/src/fortiswired.cpp) aligned. A second approved source still needs fresh authentication. Run the [managed source change test](../vpn/point/README.md#managed-gateway-qualification) for changes to admission. For unknown IP changes use `FW_ROAM_TEST=dynamic` and verify both cookie binding and pin enforcement. Carrier handovers on physical phones remain unqualified.

## 1. Orient yourself before editing

The workspace contains three independent Git repositories. Paths below assume they are siblings. Check the actual branch, commit and uncommitted work in each relevant checkout. Branch names and commits here identify the evidence snapshot, not instructions to switch branches.

| Repository | Evidence snapshot | Responsibility |
|---|---|---|
| node |  `vpn`, this revision | C++20 protocol, profiles, lab workers, benchmarks and this guide |
| node-os | `fortiswire/remove-wireguard`,  `1613acf` | Kernel, image, firewall, isolated network tests and temporary staging lifecycle |
| vpn | `main`, `76de332` | Flutter, Android VpnService, JNI, independent probe and desktop diagnostics |

From the workspace root, inspect each checkout without changing it.

```sh
for repo in node node-os vpn; do
  git -C "$repo" status -sb
  git -C "$repo" log -1 --oneline
  git -C "$repo" remote
done
```

If a sibling is missing, work on the available components and identify the missing integration evidence. Check actual remotes before publishing. Keep personal paths, SSH details, IP addresses, credential material and generated packages out of tracked reports. Previous staging permission applied to the requested test. A saved guide grants no authority to deploy.

## 2. Pick the data path

| Task | Start here | Contract |
|---|---|---|
| Inner packet encoding and route checks | [record.hpp](../vpn/fortiswire/include/fortiswire/record.hpp), [packet.hpp](../vpn/fortiswire/include/fortiswire/packet.hpp) | Portable storage, validation and borrowed views. The small [C ABI](../vpn/fortiswire/README.md) exposes diagnostics. |
| DTLS, authentication or cipher choice | [session.hpp](../vpn/include/session.hpp), [cipher_policy.hpp](../vpn/include/cipher_policy.hpp), [ALPN](../vpn/include/fortiswire.hpp) | Connected UDP socket, mutual authentication, one agreed application profile |
| Linux batching or offloads | [fortiswire.cpp](../vpn/src/fortiswire.cpp), [worker.hpp](../vpn/fortiswire/include/fortiswire/worker.hpp), [adaptive.hpp](../vpn/fortiswire/include/fortiswire/adaptive.hpp), [segmented_io.hpp](../vpn/include/segmented_io.hpp) | Supervised `fortiswire/1`. Loopback UDP, TUN and control descriptors 3, 4 and 5. One association per queue. |
| Private point connection | [link.cpp](../vpn/src/link.cpp), [point_worker.hpp](../vpn/include/point_worker.hpp), [point_state.hpp](../vpn/include/point_state.hpp) | `fortiswire/point/1`. The Linux tool and embedded Android client share the transfer loop. |
| Device reservations | [fortiswired.cpp](../vpn/src/fortiswired.cpp), [point_lease.hpp](../vpn/include/point_lease.hpp) | `fortiswire/pool/1`. Up to 32 ordered slots, separate listener ports, allowed outer IPv4 addresses, distinct pins and individual TUNs. |
| Flutter internet exit | [exit_route.hpp](../vpn/include/exit_route.hpp), [point lab](../vpn/point/README.md) | `fortiswire/exit/1`. Pool approval plus directional public-address policy. One unpadded member. |
| Shared Linux gateway | [shared_gateway.hpp](../vpn/include/shared_gateway.hpp), [tests](../vpn/point/README.md#shared-gateway-and-handover) | `FW_SHARED_GATEWAY=yes`. One restricted poll loop and one TUN broker. Linux dual stack uses `FW_DUAL_STACK=yes` on both exit peers. |
| High session counts | [session_engine.hpp](../vpn/include/session_engine.hpp), [receiver.hpp](../vpn/include/receiver.hpp) | Separate shared epoll fixture. The 10,000-session experiment does not establish gateway capacity. |

Edit the canonical portable headers under `vpn/fortiswire/include/fortiswire/`. Several corresponding headers in `vpn/include/` only forward to those files. The native Node HTTP executable, preview library, supervised worker and exit service have different entry points. The experimental [TLS stream backend](../vpn/include/stream.hpp) is separate from DTLS.

## 3. Preserve the protocol invariants

### Identity and negotiation

- The current DTLS build uses pinned OpenSSL 3.5.10. Check the [dependency script](../scripts/fetch-openssl.sh) and build scripts when upgrading. DTLS owns key agreement, nonces, sequence numbers, authentication tags and replay handling.
- Verify the certificate chain, expected role name, exact provisioned leaf pin, approved suite and exact ALPN before admitting traffic. Keep tickets, session caching and renegotiation disabled. Any wire change needs an explicit compatibility decision, negative tests and an updated specification.
- Both endpoints evaluate [local acceleration](FortisWire.md#cipher-selection) at credential creation. x86 checks CPUID leaf 1 ECX bits 25 and 1. ARM64 Linux and Android check AES and PMULL in AT_HWCAP. Apple silicon reads the corresponding sysctls. Both accelerated peers select AES-128-GCM. A missing flag or unknown platform restricts that peer to ChaCha20-Poly1305. AES-256-GCM is a benchmark control. No common suite means setup fails.
- Run `./fortis-link --cipher-info` on the target to inspect the local offer. Only the authenticated session's `negotiated_suite()` establishes the outcome. OpenSSL feature masks affect library dispatch independently of the operating system probe. Changing suites requires fresh admission.
- [canConnect](../vpn/fortiswire/include/fortiswire/access.hpp) denies a missing policy. The shared engine invokes it on admission and renewal. [preview.cpp](../vpn/fortiswire/preview.cpp) contains the debug-only permissive callback. Never wire that callback into a real connection. Production still needs a trusted binding between devices, credentials, authorization and leases.

### Packet ownership and validation

- A v1 application record has a version byte, member count, 16-bit padding length and length-prefixed IP members, in network byte order. Validate the whole record before delivering any member. Enforce the negotiated profile's member and padding limits even when the generic codec accepts more.
- The codec permits up to 16 members. The supervised worker uses up to four, unpadded. The exit permits exactly one. Inner MTU is 1,420 bytes. Bound plaintext by the smaller of 1,435 bytes and the DTLS data MTU. Validate IPv4 headers, addresses, checksum, fragmentation flags and TCP or UDP lengths. The current exit excludes private, reserved and metadata destinations. Do not equate IPv6 kernel support with IPv6 tunnel support.
- The point worker synchronously finishes inbound delivery before reusing its 16 KiB scratch area for an aligned outbound packet. Read beyond the inner MTU to detect oversized datagrams. A future asynchronous consumer must own its bytes. A short or ambiguous encrypted write ends the session. Never replay an already sent prefix.
- A shared worker owns its slots on one thread. Match worker, slot, generation, live lease and transport state. Old handles stay invalid after renewal. Check expiry between records even in a single drain. Preserve peer isolation, record budgets and fail-closed behavior under partial failure.

### Session lifecycle

- Supervised activation uses a private readiness and grant channel. The point path has its own encrypted controls and local supervisor. After authentication a fresh acknowledgement triggers configuration. Both grants precede forwarding. Pooled controls append the assigned slot. Do not accept a route chosen by a client.
- [PointState](../vpn/include/point_state.hpp) limits setup to six seconds after handshake, requires an advancing acknowledgement within six seconds and caps the association at four minutes. Normal controls run once a second, with shorter setup and recovery intervals. Data and duplicate controls cannot extend liveness.
- [Lifetime](../vpn/include/session.hpp) independently limits an endpoint to five minutes or 1,048,576 successful writes. High throughput can exhaust the counter much earlier. Preserve the limits until replacement is tested. The [supervised group handover](../vpn/tests/group.cpp), the shared gateway replacement and the Android staging reconnect follow different paths.
- A protected connection needs separate evidence for authentication, routing, working HTTPS and observed exit address. An HTTPS failure is not proof of failed authentication. Never carry a previous successful verification across a reconnect.

## 4. Follow the kernel and client boundaries

**Node OS.** Read `node-os/docs/fortiswire-kernel-check.md`, `node-os/tools/fortiswire/README.md` and `node-os/CLOUD_PROVIDERS_REQUIREMENTS.md`. The x86-64 build omits WireGuard and includes the restricted FortisWire driver with AEGIS-128L by default. Check image/kernel/fortiswire and the kernel provenance before changing the control ABI. The managed gateway uses OpenSSL in userspace. Linux provides TUN, UDP, routing, optional segmentation and aggregation, nftables, connection tracking and NAT. Preserve provider NICs, storage, boot and recovery. Containers use the host kernel. A container test does not prove a guest image boots. A kernel image size delta cannot establish RAM savings.

**Flutter Android.** In `vpn`, start at `lib/android_lab.dart`, then `android/app/src/debug/kotlin/io/fortisnet/vpn/{MainActivity,FortisService,RetryPolicy}.kt` and `android/app/src/debug/cpp/wire.cpp`. The JNI build consumes the sibling Node headers. Rebuild it after C++ changes. Android owns the TUN and protects the outer UDP socket from routing back into the tunnel. The debug service retains the TUN while retrying at 1, 2, 4 and 8 seconds following a previously ready session. Exhaustion or initial failure leaves traffic blocked while the service holds the route. Process death, permission revocation and explicit disconnect have different consequences. This is not a production kill-switch guarantee.

**Flutter iOS.** Both mobile apps use `io.fortisnet.vpn`. Read `vpn/ios/README.md`. Run `sh tool/build-ios-wire.sh` from Flutter after cleaning build outputs. Runner manages the system configuration and the `io.fortisnet.vpn.PacketTunnel` extension links the same C++ worker as Android. Both targets require Network Extensions and the same Keychain access group. The signing adapter is now in `vpn/native/platform_key.hpp`. The [integration report](FortisWire.md#ios-packet-tunnel) records the limits of the tests. Run `sh tool/test-ios-wire.sh` for the macOS loopback test, and RunnerTests for simulator checks. Never use test credential generation with a production CA. Device provisioning, physical Secure Enclave use, internet exit, packet loss and network transitions on iPhone need separate evidence.

**Other clients.** The macOS desktop preview and isolated Linux diagnostics do not establish a system-wide desktop VPN. Physical Android release builds and independent iOS, macOS, Windows and Linux product adapters still need qualification. Keep host routes and DNS unchanged during isolated tests. Use the disposable FortisLab emulator for full-device testing.

## 5. Verify the change

Choose checks for the touched path. Commands below run from the **node checkout** unless marked otherwise. See [lab prerequisites](../vpn/README.md) for cached images, TUN, toolchains and dependency archives. Use a fresh directory for generated packages. Report skipped or blocked tests explicitly.

| Change | Checks |
|---|---|
| Codec, sessions, scheduling | `sh vpn/lab.sh test`, `sh vpn/lab.sh asan`, `sh vpn/lab.sh fuzz`. Exercise malformed records, stale handles, expiry, duplicate and partial delivery, wrong pins and incompatible profiles. |
| Cipher or offload | [Transport matrix](../vpn/tests/transport.cpp) and [segmentation tests](../vpn/tests/segmented.cpp) run in the lab. Test both cipher choices and unsupported offloads. |
| Session density | `sh vpn/lab.sh engine`, `sh vpn/lab.sh churn`, [scale methodology](benchmarks/scale/README.md). Distinguish server-only growth from combined client and server RSS. |
| Point worker | `sh vpn/point/linux-test.sh`, `FW_POOL_TEST=1 sh vpn/point/linux-test.sh`, `sh vpn/point/pressure-test.sh PATH_TO_FORTIS_LINK` with a Linux binary |
| Node OS | From node-os run `python3 -B tools/kernel_config.py`, `python3 -B tests/kernel_config_test.py`, `python3 -B tests/kernel_baseline_test.py`. Follow the kernel guide for guest boot and gateway tests. |
| Flutter | From vpn run `flutter test test/android_lab_test.dart`, then `sh tool/build-android-wire.sh` for Android native changes. From vpn/android run `./gradlew :app:testDebugUnitTest`. |
| Local candidate | `sh vpn/qualify.sh` builds and tests locally, then checks stored measurements against the worker hash. It does not repeat throughput trials or authorize release. |

For a new supervised binary, collect new data before updating a retained hash. On an idle native ARM64 Linux lab run the following from node. Repeat the measurement separately with the same binary. The two runs must use independent output files.

```sh
set -eu
out=$(mktemp -d)
sh vpn/build-fortiswire.sh "$out/pkg"
for run in paired repeat; do
  FW_QUEUE_RUN=adaptive sh vpn/tests/fortiswire.sh "$out/pkg" >"$out/$run.csv" 2>"$out/$run.log"
  python3 -B vpn/bench/segment_report.py "$out/$run.csv" >"$out/$run.md"
  python3 -B vpn/bench/guard_mixed.py "$out/$run.csv"
done
cat "$out/pkg/SHA256SUMS"
```

The [guard](../vpn/bench/guard_mixed.py) compares unrounded medians for one and two queues, mixed and duplex, with a maximum 1% throughput loss against batch-only mode. A supplied CSV to `vpn/qualify.sh` needs independent binary provenance. Keep failed results, source revisions, hardware, modes, hashes and raw measurements. Do not relax the budget to pass.

### Diagnosing a failure

| Symptom | First checks |
|---|---|
| No authenticated session | Match endpoint, ALPN, common suite, role, CA, pin, outer source constraint and reservation. Check that the Android socket is protected. |
| Handshake succeeds, no traffic | Check grants, lease address, adapter MTU, TUN state, forwarding, return path, DNS and firewall counters in the isolated environment. |
| Tunnel open, HTTPS failed | Keep the current association for a retry. Test the independent exit address and record DNS, connect, TLS and HTTP outcomes separately. |
| Disconnect under sustained load | Correlate write count, lease age, acknowledgement progress and backpressure with the first error. |
| Throughput regression | Identify the actual worker and hash, confirm equal load and idle host, then compare both queue counts, duplex, CPU per packet and p99. |

**Cloud tests.** Use a currently authorized dedicated staging target, verified SSH host key, disposable identities and the applicable operations skill. Follow both sibling READMEs and the [Android run report](benchmarks/duplex/android.md). The gateway temporarily changes forwarding and firewall rules. Confirm cleanup of the listener, interfaces, rules, credentials, temporary directory and emulator even after failure. Do not reuse a personal device or release a test APK.

## 6. Interpret evidence and plan the next change

| Evidence | What it establishes |
|---|---|
| [Native WireGuard comparison](benchmarks/recheck/README.md) | In the recorded VM mixed 64-packet bursts FortisWire delivered 2.63× throughput with 43% less estimated busy CPU. Container memory grew 7.18 versus 1.11 MiB. Loopback bytes are not a cloud billing estimate. |
| [Cipher comparison](benchmarks/recheck/ciphers.md) and [point measurements](benchmarks/point/memory.md) | AES won with acceleration in the primitive tests. ChaCha reduced worker CPU with restricted ARM features. The point change saved about 48 KiB of resident stack per endpoint. |
| [Duplex fix](benchmarks/duplex/README.md) | Mixed turns cap at eight per direction until a uniform multi-packet sample or reset. Both retained runs passed. Duplex throughput improved 4.9–10.0% against batching, with 1.1–9.0% more CPU per packet and variable p99. |
| [Android cloud test](benchmarks/duplex/android.md) | Both suites passed five independent exit checks and recovered on the original Android TUN. The initial AES HTTPS check needed a retry. The rate-limited emulator cannot establish real throughput or phone battery use. |

### Recommended order of work

1. **Continuity.** Exercise overlapping replacement near both time and write limits under load. Verify live TCP, loss, replay protection and revocation across handover, network changes and sleep.
2. **Identity.** Bind secure on-device keys to enrollment, authorization, leases, renewal and revocation. Test denial, expiry, rotation and isolation. Keep preview and production credentials separate.
3. **Routing and privacy.** Extend the restricted IPv4 lab deliberately. Qualify DNS, IPv6, ICMP, path MTU, NAT, network changes and leak prevention through process loss. The cloud fixture currently allows selected DNS and public HTTPS only.
4. **Scale and performance.** Integrate the shared engine and batching into the real exit only after measuring fairness, memory, queue pressure, battery and tail latency. Profile actual NIC queues, IRQs, copies and CPU before kernel changes. Repeat on supported providers with realistic client identities.
5. **Product and assurance.** Test physical phones and desktop adapters, secure storage, background operation and rollback. Run multi-day churn, independent interoperability, security and privacy reviews. Evaluate DTLS 1.3 separately with versioned compatibility tests.

See the [engineering queue](../TASKS.md) for additional experiments. Treat targets as proposals until measured. When changing a protocol invariant, update its tests, [specification](protocol/specification.md), [manual](FortisWire.md) and affected sibling documentation together. Refresh this guide's evidence links when a newer result supersedes one above.

## Ten release phases and evidence gaps

Updated 14 December 2026. Use Node OS `1613acf` and Flutter `76de332` together with this Node revision. The [session and supervisor contract](FortisWire.md#mobile-session-refresh-and-per-device-suspension) explains the new local events. Rebuild JNI whenever the shared headers change. The [measurements](benchmarks/handover/README.md) cover supervised workers and the shared gateway.

| Phase | Implemented or exercised | Still required for release |
|---|---|---|
| 1. Continuity | Overlapping admission, retained TUN, continuous Linux TCP across two replacements and continuous Android IPv6 TCP during planned refresh with both cipher profiles. | Test TCP and key replacement over sleep, handoff and heavy loss with both cipher profiles. |
| 2. Identity | Pinned authentication, per-slot suspension, Android Keystore P-256 signing, signed challenge, one-use issuer and authenticated saved profiles. | Hardware-backed device keys, enrollment, fleet revocation, credential rotation and audit history. |
| 3. Routing | Public IPv4, alternate TCP and UDP DNS denial in Linux, Android TCP 80 and UDP 123 outage checks and mobile dual stack to an isolated IPv6 backend. | Public IPv6 egress, DNS fallback, path MTU and ICMP errors. |
| 4. Server | All 32 reserved slots active, isolated broker stall and 32 reconnects with stable descriptor counts, abrupt worker and broker termination with explicit restarts. | Sustained high traffic, multi-core scaling, worker failure isolation and automatic service recovery. |
| 5. Android | ARM64 emulator, negotiated cipher, recovery, per-session byte totals and verified HTTPS. | Physical devices, production signing, protected profile storage and always-on behavior. |
| 6. Kernel | Direct kernel boots with the cached test root on three QEMU storage buses. Separate Docker forwarding tests. | Boot the release image and measure real NICs, IRQs and offloads per provider before tuning. |
| 7. Other platforms | Desktop debug FFI, direct Linux UID checks, isolated Linux HTTPS, iOS extension build, native Apple loopback and packet bridge tests. | Qualify the Linux GUI with route and resolver recovery. Qualify the signed iOS tunnel on devices and implement macOS and Windows adapters. |
| 8. Resources | Background Flutter polling stops. Android debug CPU, RSS and swap samples plus gateway cgroup counters. | Device energy, thermal, memory and connection quality under field conditions. |
| 9. Endurance | Three 512-session fixture runs, 24,576 renewals total and two-device gateway reconnect tests. | Multi-day tests across provider hardware, architectures and network changes. |
| 10. Assurance | Debug and release FFI export checks, fuzzing, sanitizers and negative admission tests. | Independent review, remediation, rollback rehearsal and a controlled beta. |

See the [14 December results](benchmarks/handover/README.md), including the failed loaded throughput repeat. Keep the benchmark and the real gateway results separate. Run `FW_ROUTED_V6=1 sh tools/fortiswire/gateway-test.sh "$PACKAGE" "$NODE_OS_IMAGE"` in Node OS for two isolated bridges. Public egress requires separate evidence.

For device generation and issuer checks see [local enrollment](FortisWire.md#local-enrollment-and-linux-desktop-control). In Node OS run `sh tools/fortiswire/test-issue-device.sh` and `FW_DESKTOP_TEST=yes FW_SHARED_GATEWAY=yes FW_PUBLIC_TRANSPORT=yes sh tools/fortiswire/internet-test.sh "$PACKAGE" "$NODE_OS_IMAGE"`. The direct desktop harness uses a non-root Linux caller. It does not launch Flutter. Both Android launchers now use the same enrollment and profile activation helper. Use a fresh emulator each time. The staging path needs a separate retest after this change. Never copy a PEM private key to Android.

Run `FW_SANITIZE=yes sh tool/test-platform-key.sh` from Flutter for the OpenSSL adapter. It uses disposable software signers with different keys on simultaneous threads. Test the actual Android Keystore by launching the local emulator. After a successful connection and explicit Disconnect in public IPv4 mode, run `python3 -B tool/check-android-profile.py` from Flutter with the app visible. It checks saved profile rejection and recovery. The app must have already obtained Android consent. Never run these tests with a personal profile.

For the emulator, run `sh tool/fortiswire-android.sh --local` from the Flutter checkout. A successful local exit-IP match can also occur over direct routing. Require independent VPN/DNS checks, gateway counters and a negative outage probe. For the separate desktop path run `sh tool/test-native.sh`, then `FW_FLUTTER_TEST=1 sh tool/fortiswire-internet.command`. Keep these local tests separate from any deployment.

For the [mobile dual-stack results](benchmarks/mobile-dual/README.md) use `FW_DUAL_STACK=yes FW_PUBLIC_TRANSPORT=yes sh tool/fortiswire-android.sh --local` from Flutter. Connect and enter `stream6`. After the stream finishes, enter `recovery` to check public TCP before, during and after suspension. The launcher requires the same Android interface and gateway interface, a new authenticated association and exactly one backend connection. To record Android resource counters run `python3 -B tool/sample-android.py` while the probe is visible. The launcher still defaults to IPv4. Run `FW_CHURN_TEST=1 FW_POOL_TEST=1 FW_SHARED_GATEWAY=yes sh vpn/point/linux-test.sh` from Node to check 32 sequential reconnects. The distinct 32-slot simultaneous test and the paused broker check run in `sh vpn/qualify.sh`.
