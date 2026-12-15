# FortisWire VPN laboratory

[Start here for agent handoff, code ownership and tests](../docs/FortisWire-agent-guide.md).

[Hardware-aware DTLS selection](../docs/FortisWire.md#cipher-selection) uses AES-128-GCM when both peers have accelerated AES and GHASH, otherwise ChaCha20-Poly1305. Run `./fortis-link --cipher-info` to inspect the local policy.

[Test concurrent device reservations](point/README.md#concurrent-clients) with independent client pins and private routes. See the [fixed-worker regression check](../docs/benchmarks/pool/README.md).

[Run the Flutter private link lab](point/README.md) for two separately authenticated Linux peers, a private route, DNS and a TCP echo test.

[FortisWire v1 protocol and Linux integration](../docs/FortisWire.md) covers the automatic lab default, controls, lease expiry and queue supervision. [Matched measurements with AEGIS-128L](../docs/benchmarks/aegis-memory/README.md) compare the isolated supervised worker against native Linux WireGuard. [Earlier DTLS measurements](../docs/benchmarks/recheck/README.md) remain available. See [cipher tests](../docs/benchmarks/recheck/ciphers.md) and the [earlier processing policy comparison](../docs/benchmarks/worker/README.md). The [qualification check](../docs/security/fortiswire-qualification.md) checks the [duplex measurements](../docs/benchmarks/duplex/README.md) against the worker hash and the existing 1% budget.

[Build and verify the WireGuard-free Linux lab and native node](../docs/deployment/fortiswire.md).

This C++20 experiment is a separate build. Nothing in the node executable starts a VPN listener, creates devices or changes a production lease. Use [the specification](../docs/protocol/specification.md), [threat model](../docs/security/threat-model.md), [evidence](../docs/benchmarks/results.md) and [project log](../PROJECT_STATE.md) together.

The [shared session engine](include/session_engine.hpp) runs with `sh vpn/lab.sh engine`. See [routing and mixed traffic results](../docs/benchmarks/shared/README.md) and the [debug access policy](fortiswire/README.md#connection-policy).

## Standalone worker defaults

The fixed-route `fortiswire` worker negotiates AEGIS-128L by default when both peers have suitable hardware and pass the library self-test. It uses DTLS record protection if the extension is unavailable. Strict benchmark builds require AEGIS. Adaptive packing can protect up to four queued packets with one tag. The kernel driver supports one packet per record. The managed `fortiswired` and `fortis-link` internet paths retain separate DTLS policies.

Use `sh vpn/build-fortiswire.sh NEW_DIRECTORY` for the standalone package. The build pins libaegis 0.9.1 to the Node OS revision and includes its MIT licence. Set FW_AEGIS_SOURCE to an absolute local Git checkout containing the pin for an offline build. Direct Makefile builds need libaegis headers and library or AEGIS_DIR pointing to the extracted source. Check local eligibility with `fortiswire --cipher-info`. The preferred cipher is a local capability, and a session still needs peer agreement.

## Run

From the node checkout, use Docker, Python 3 and an OpenSSL 3 CLI. The scripts generate a private temporary CA and disposable test keys and remove them at exit. No server or account credentials are needed. The default local ARM64 images are fortis-kernel-toolchain-qualification:20261202 (GCC 13.3, make, OpenSSL development files), fortis-node-develop-sanitize:ubuntu26 (Clang 18, compiler-rt and make) and the Node OS image in bench/run-kernel.sh. Set BUILDER, SANITIZER or NODE_OS to use equivalent preloaded images. The offline containers do not install packages. For native Linux with GCC, make and OpenSSL 3 development headers use make -C vpn check and make -C vpn benchmarks.

```sh
sh vpn/lab.sh test
sh vpn/lab.sh asan
sh vpn/lab.sh tsan
sh vpn/lab.sh fuzz
sh vpn/lab.sh stress
sh vpn/lab.sh bench /tmp/fortis-new-results
python3 vpn/bench/report.py /tmp/fortis-new-results
python3 vpn/bench/report.py docs/benchmarks/209180a
gzip -dc docs/benchmarks/209180a/synthetic.csv.gz | python3 vpn/bench/classify.py
```

On macOS run `sh vpn/tests/macos.sh` after building the node's OpenSSL dependency. Override OPENSSL_ROOT with the source path if necessary. The script expects the adjacent -build directory. This runs the desktop socket, lease and session tests. It creates no platform network extension.

### Linux integration only

Use these commands **only on a disposable Docker test machine**. The wrappers request namespace NET_ADMIN, an isolated network, and, for TUN only, access to the TUN cloning device. Run the wrappers as written. Do not invoke the internal kernel setup script directly. They create transient interfaces named lab1 and lab2, use documentation addresses and remove the containers on exit. Kernel support is required. No physical NIC, host net namespace, persistent route, external peer or public listener is involved.

```sh
sh vpn/bench/run-kernel.sh > /tmp/kernel.csv
sh vpn/bench/run-tun.sh > /tmp/tun.csv
sh vpn/bench/run-tun.sh tcp
```

## Reusing the interfaces

1. Start with [packet.hpp](fortiswire/include/fortiswire/packet.hpp), [record.hpp](fortiswire/include/fortiswire/record.hpp) and [worker.hpp](fortiswire/include/fortiswire/worker.hpp). These do not require OpenSSL or Linux headers. The codec consumes one session's descriptors and returns the consumed prefix. The receiver validates the complete group before returning borrowed spans. Do not retain views beyond buffer reuse.
2. Give each worker a unique ID, a trusted capacity, credentials and one owner thread. A transport must provide ready, capacity, write and read. The latter accepts 16 KiB of writable scratch and returns an authenticated span. It owns replay prevention, key lifetime and binding. [session.hpp](include/session.hpp) supplies the datagram adapter. [stream.hpp](include/stream.hpp) provides a mutually authenticated TLS 1.3 carrier. Choose Carrier::stream explicitly for a stream lease. The adapter type must agree with the lease. Socket ownership must outlive the adapter. Contexts are per worker. Cross-thread handoffs must transfer ownership and cannot share a live session.
3. Bind the authenticated endpoint to a control-plane-approved source, destination, policy and monotonic deadline. Use only local handles. Dispatch at most one record per ready peer before rotating. Call sweep with a fixed budget during idle turns. Close sessions before destroying sockets. The benchmark does not provide a production event loop.
4. See [the TCP exercise](bench/tcp.cpp) and [worker tests](tests/worker.cpp). [batch.hpp](include/batch.hpp) is an independent Linux mmsg experiment. The DTLS adapter still performs individual record I/O. The unauthenticated measurement controls are separate binaries without any negotiation or fallback path.

Keep changes isolated. Rerun the relevant checks and append the exact revision, flags, workload, raw measurements, failures and unresolved assumptions to the project records. Do not promote an experiment based on a loopback result.

## Matched comparison against native WireGuard

The default runs the FortisWire executable with automatic processing against native WireGuard. Set `FW_COMPARE=legacy` to reproduce the in-process controls. The historical [head-to-head report](../docs/benchmarks/matched/README.md) uses asynchronous Fortis endpoints and a shared application generator. Run the following only on the disposable Docker system described above. The driver uses the same isolation settings as the TUN and kernel tests. Keep other workloads idle throughout.

```sh
sh vpn/bench/run-compare.sh > /tmp/vpn-comparison.csv
python3 -B vpn/bench/compare_report.py < /tmp/vpn-comparison.csv > /tmp/vpn-summary.csv
python3 -B vpn/bench/compare_html.py < /tmp/vpn-comparison.csv > /tmp/vpn-comparison.html
python3 -B vpn/tests/compare_report_test.py
```

### Session scale

Use [the isolated scale runner](../docs/benchmarks/scale/README.md) for a paired memory comparison at 100, 1,000 and 10,000 simultaneous authenticated sessions. It builds pinned OpenSSL 3.5.10 from the local archive. This test needs no TUN device or network capabilities.

### Lifecycle and scheduling

[Verification and remaining release gates](../docs/benchmarks/lifecycle/README.md) cover the pinned Linux receiver, expiry, DTLS retransmission, fair scheduling, churn, resource exhaustion and TCP continuity. Use `sh vpn/lab.sh churn` and `sh vpn/lab.sh dispatch` to produce the two CSV inputs for `vpn/bench/lifecycle_report.py`.

### Linux queue experiments

[Queue results and reproduction](../docs/benchmarks/queues/README.md) compare bounded adaptive processing, CPU affinity and one to three TUN queues. The segmented UDP socket experiment runs separately with `sh vpn/lab.sh segments`.

Use `FW_BATCH_TEST=segments sh vpn/tests/fortiswire.sh` to exercise the encrypted path. [Measurements and reproduction](../docs/benchmarks/udp-live/README.md) cover mixed and fixed sizes.

## Paid access qualification

The managed gateway accepts opt-in paid-private and paid-exit modes. Both require a current issuer pin and a matching short-lived signed lease. See include/paid_leases.hpp, include/shared_gateway.hpp and the sibling account-page/docs/architecture.md. Run the isolated gateway test with `FW_PAID_TEST=1 FW_MANAGED_TEST=1 FW_SHARED_GATEWAY=yes FW_POOL_TEST=1 sh vpn/point/linux-test.sh`. Do not switch to an unpaid mode to recover a publisher outage.
