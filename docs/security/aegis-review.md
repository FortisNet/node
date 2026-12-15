# AEGIS-128L engineering review · 15 December 2026

**Scope update.** New x86-64 Node OS kernel builds include the restricted AEGIS-128L driver by default. The standalone fixed-route worker prefers AEGIS-128L on eligible peers. The original review below predates that change. The managed internet gateway and Flutter releases retain their previous profiles. This internal review covers the isolated [record layer](../../vpn/include/aegis_lab.hpp), [endpoint](../../vpn/include/session.hpp), Android test build and Flutter status reporting. Independent protocol review remains open. The experiment uses a private extension to the existing handshake. The [IETF proposal](https://datatracker.ietf.org/doc/draft-denis-tls-aegis/) targets DTLS 1.3 and other newer transports. It does not specify this DTLS 1.2 exporter construction.

## Findings and changes

| Area | Result |
|---|---|
| Ambiguous qualification | Compatibility mode permits a mutually supported DTLS fallback. Added FW_REQUIRE_AEGIS for both test peers. Missing offer or echo fails admission. The switch requires either the loopback or London test build at compile time. Direct London builds always require strict mode. |
| Implementation verification | Added a startup encryption and decryption check against [AEGIS-128L vector 1](https://www.ietf.org/archive/id/draft-irtf-cfrg-aegis-aead-15.html#appendix-A.2.2). The selected backend must pass before advertising support. |
| Key derivation | Require a completed handshake, verified peer certificate, exact ALPN, Extended Master Secret and no resumption. The exporter label and context separate this use from other protocols. Point workers retain their pre-forwarding pin checks. See [RFC 5705](https://www.rfc-editor.org/rfc/rfc5705) and [RFC 7627](https://www.rfc-editor.org/rfc/rfc7627). |
| Lifecycle | Previously an expired endpoint could reach initialization through another step call. Refuse reinitialization once admitted. Existing expiry checks already prevent writes after expiry. Tests cover repeated steps, retirement and fresh-session isolation. |
| Rejected records | Clear the affected output span after failed authentication. Check replay state only advances on a valid record. Test modified counters, tags and bodies, truncated and oversized datagrams, duplicates, reordering, reflection and stale keys. |
| Release separation | Build and sign an isolated copy of the debug APK with a disposable key. The Android service accepts L only on a bound debug emulator fixture for loopback or the designated London slot. The release analyzer checks for the lab exporter and cipher markers in the packaged native library. |

## Evidence and remaining work

Run `sh vpn/tests/aegis.sh` in Node to exercise the ordinary DTLS matrix, compatibility and strict modes. The strict C++ test also passed with AddressSanitizer and UndefinedBehaviorSanitizer on the host. The linked crypto libraries were not sanitizer-instrumented.

In the sibling VPN checkout run `sh tool/fortiswire-android.sh --aegis`. The one-use Android emulator enrolls a device key, establishes an app-only VPN interface and runs the pinned test gateway inside the emulator. Require both the Flutter cipher label and receipt of a decrypted inner packet at the gateway. The gateway discards user traffic and does not provide an internet exit. This loopback build cannot open an off-host FortisWire session.

Before external qualification, verify the target SSH host key independently. Use an isolated, bounded staging path with disposable identities, no public enrollment and a mandatory AEGIS data cipher. Separately verify bidirectional packet delivery, HTTPS, observed exit address, DNS, loss, roaming, renewal, revocation and cleanup. A production decision also needs independent review of the protocol composition, handshake loss handling, downgrade policy, nonce and usage bounds, and interoperability on physical hardware.

### London staging observation

On 15 December 2026 the ARM64 Flutter emulator completed an AEGIS-required session with a temporary unprivileged x86-64 Node OS test process on the London droplet. The provider boot console independently confirmed the SSH host key. The app displayed AEGIS-128L and the server reported authenticated inner packet receipt. The temporary directory was removed and verified absent. SSH carried the encrypted datagrams between local sockets. That SSH test covered no direct UDP or internet exit traffic.

### Direct UDP and public IPv4 verification · 15 December 2026

The separate strict London test profile connected the Flutter Android ARM64 emulator directly to the x86-64 Node OS gateway at 138.68.172.190 over UDP 41212. SSH handled provisioning and observation only. A temporary source-restricted firewall rule admitted the emulator uplink. The existing gateway stayed online. The server had a connected UDP socket and counters on fwpoint10 showed inner packets in both directions.

A separate Android application checked the active network, default IPv4 route, configured DNS and absence of unexpected IPv6 unicast routes. It made three fresh, certificate-validated HTTPS requests to Cloudflare per run, without binding the sockets to a particular network. All six connected observations returned the London address. The Flutter app also reported AEGIS-128L. Both builds required AEGIS and rejected fallback.

The first run still reported a VPN on a fixed two-second post-tap check. That run did not establish successful teardown. The repeated test waited for the Flutter Disconnected state and disappearance of Android tun0. After a single Disconnect tap, the independent app confirmed a non-VPN network and the original pre-test public address. The test removed the temporary listener, firewall rule, adapter and credentials after both runs. The public tester address is omitted from this report.

This qualifies Android emulator IPv4 exit behavior on the tested network. It does not establish a disconnect time bound, comprehensive leak protection, physical-device performance, roaming, long-session stability or independent security approval.

### One-hour Android stability and interruption test · 15 December 2026

The [extended Android test](../../../vpn/DEVELOPMENT.md#one-hour-android-stability-and-leak-test) used an ARM64 Android 35 emulator at 20 Mbps each way and a strict x86-64 London UDP peer. The independent app confirmed a distinct pre-test public address, then 138.68.172.190 on all three initial HTTPS requests.

| Check | Observation |
|---|---|
| Wi-Fi → simulated mobile → Wi-Fi | Android validated both transport changes. The first mobile request timed out. The second reached London. Returning to Wi-Fi succeeded on the first request. The same Android VPN network ID was present at each check. |
| 15-second gateway outage | The source-restricted rule dropped 50 datagrams. A fresh UDP DNS exchange and an HTTPS request timed out. Both worked on the first check after the wait, with the London exit restored. The wait prevents precise recovery timing. |
| Emulator uplink during switching and outage | 23,851 outbound packets matched the London UDP endpoint. Zero matched direct 1.1.1.1 port 53 or 443 or global IPv6 destinations in 2000::/3. The active global IPv6 TCP probe never connected. The emulator lacked a verified working native global IPv6 path. |
| Steady state after recovery | 3,609 seconds, 174/174 fresh HTTPS requests returned London on the first attempt. 17 fresh gateway admissions were consistent with the 210-second session schedule. Median elapsed request time was 225 ms, nearest-rank p95 281 ms and maximum 1,204 ms. These are app HTTPS timings including TLS, not tunnel RTT. |
| Disconnect | One tap restored the baseline public IP. The temporary interface, listener, test rules and directory were absent. All eight existing listeners remained. |

The capture covered transitions only. Periodic checks cannot rule out short interruptions between requests. No certificate renewal occurred. The two emulator transports share an external uplink. The first handover timeout remains an open continuity issue. Earlier fixture runs also found a shell read failure on the forwarding flag and an Android shell permission error. The successful run used the original forwarding read and Android connectivity service observations.

Automatic cipher selection in the isolated builds distinguishes fixed ChaCha20-Poly1305 from automatic ChaCha handshake selection. Even with AES and no carryless multiplier, a fixed suite cannot advertise AEGIS. The automatic profile can advertise it with a working backend and known AES capability. On x86 this also requires OS-enabled AVX. Both peers must agree. Host, Linux ARM64 and x86-64 container tests passed. Apple loopback tested all three data ciphers. The unsigned Android release bundle passed exclusion checks.

**Release decision.** Retain the experimental boundary. Require independent review of the private DTLS exporter and record construction, loss and downgrade qualification, physical Android and Apple tests on different public addresses and native IPv6, process-death lockdown tests, credential renewal and revocation under sustained traffic, and representative device power and throughput measurements before a general default change.

### Follow-up client qualification · 15 December 2026

The strict profile remains restricted to tests. These are internal checks. Independent protocol review and physical device qualification are still required.

| Test | Observed result |
| --- | --- |
| Host C++ with mandatory AEGIS | Dropping the first ClientHello on localhost triggered recovery with AEGIS still required. All 1,048,576 records arrived in sequence. A further send and readmission failed as required. The same checks passed under ASan and UBSan with uninstrumented crypto dependencies. |
| Linux containers | Both compatible and mandatory configurations passed on native ARM64 and emulated amd64. Direct records rejected the DTLS segmentation filter. A separate Linux test exercised DTLS segmentation, fallback, worker leases and ownership. |
| Differential primitive test | For every size from 1 to 1,435 bytes, libaegis 0.9.1 and libsodium 1.0.21 produced matching ciphertexts with a five-byte authenticated header. Both matched on 32-byte tags. Libsodium exposes only 32-byte tags, so the 16-byte FortisWire tag is covered by the existing known-answer vector and round trips, without a second library comparison. This test does not verify the exporter construction. |
| Apple host | Required AEGIS, standard AES and ChaCha passed the Swift/C++ loopback fixture, including signing, bidirectional IPv4 and dual-stack MTU delivery, candidate cancellation, handoff and exclusive adapter promotion. This used disposable software keys on macOS. |
| Android ARM64 | A disposable API 35 emulator displayed AEGIS-128L in Flutter. The loopback peer authenticated an inner packet from the app-only VPN. The rebuilt unsigned ARM64 release bundle passed the separate experimental-code exclusion check. |

Reproduce from the workspace root with the dependencies in each repository's development guide. The optional differential test requires libsodium with AEGIS-128L support and pkg-config.

```sh
(cd node && FW_DIFFERENTIAL=yes sh vpn/tests/aegis.sh)
(cd node-os && sh tools/fortiswire/check-aegis.sh arm64 && sh tools/fortiswire/check-aegis.sh amd64)
(cd vpn && FW_TEST_AEGIS=yes FW_AEGIS_FIRST=yes sh tool/test-ios-wire.sh)
(cd vpn && unset FW_AEGIS_LONDON_SINK && sh tool/fortiswire-android.sh --aegis)
(cd vpn && flutter build appbundle --release --target-platform android-arm64 --no-pub && python3 -B tool/check-android-release.py)
```

See the [repeat Linux comparison and memory breakdown](../benchmarks/aegis-memory/README.md). No public gateway or physical phone participated in this follow-up.
