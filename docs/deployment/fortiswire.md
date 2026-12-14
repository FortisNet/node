# FortisWire v1 and WireGuard retirement

**Lab only.** The Linux FortisWire data plane and the native HTTP node can both be built without WireGuard. They are separate programs. There is no public listener, device enrollment service for FortisWire, or production fallback path between them.

## Run the isolated experiment

Use the [lab prerequisites](../../vpn/README.md) on a disposable Docker machine. Run from the node checkout. Supply a new output directory. The local OpenSSL archive must already be present. Use `sh scripts/fetch-openssl.sh` if needed.

```sh
sh vpn/build-fortiswire.sh build/fortiswire-v1
sh vpn/tests/fortiswire.sh build/fortiswire-v1
sh vpn/point/linux-test.sh build/fortiswire-v1/fortis-link
make -j4 build/fortis_node
python3 -B tests/retired_routes_test.py
```

The [package builder](../../vpn/build-fortiswire.sh) mounts only the VPN headers, source, Makefile and checksum-verified OpenSSL 3.5.10 archive as build inputs. It produces the supervised worker, [private link worker and Linux supervisor](../../vpn/point/README.md#native-linux-server), the OpenSSL licence, an ELF dependency list and SHA-256 checksums. It builds for the Linux architecture of the builder. The test verifies the checksums before copying the executable. The manifest detects accidental changes and carries no release signature. OpenSSL build metadata uses a fixed source release timestamp. The current ARM64 supervised worker hash is retained with its [measurements](../benchmarks/duplex/README.md).

The [test supervisor](../../vpn/tests/supervisor.cpp) requires an isolated Docker network, NET_ADMIN inside that namespace and the TUN device. It creates the two transient interfaces. It drops capabilities before executing the two roles. Each uses a separate working directory and role key. The lab shares a filesystem, disposable CA and test namespace. It provides no production key isolation.

The [worker executable](../../vpn/src/fortiswire.cpp) accepts `client`, `server`, `--cipher-info` or `--version`. Both roles default to [automatic processing](../FortisWire.md). Use `--auto` to select it explicitly, `--scalar` for the original control or `--batch` for adaptive drains alone. Alternatively, `--segments` includes adaptive processing and enables [experimental Linux UDP segmentation](../benchmarks/udp-live/README.md) after peer verification. See [queue trials](../benchmarks/queues/README.md). It receives a nonblocking connected loopback UDP socket on descriptor 3, a nonblocking TUN device on 4 and a supervisor channel on 5. Both roles independently verify the certificate chain, role name, exact peer certificate and application protocol. Each signals readiness with R. The supervisor sends G only after both checks succeed. If either check fails, the supervisor closes the channels. Each process serves one peer for a maximum four-minute lease. Application traffic is limited to the two documentation addresses, inner IPv4 TCP and UDP, MTU 1,420, and the Balanced profile. The [group test](../../vpn/tests/group.cpp) also exercises a dated local grant and replacement with traffic queued during handover. The standalone executable has no automatic renewal, remote endpoints, NAT or system route management.

The default node omits the six peer and status operations. The [retirement test](../../tests/retired_routes_test.py) probes stale helper configuration and reports, missing routes, the dashboard and generated API inventory. The isolated historical comparison image alone needs WireGuard.

## Before any live deployment

The Node OS removal branch retains Linux TUN, UDP and filtering. Its isolated boot test exercises only lab fixtures. Flutter Debug can also control the isolated Linux test client. Production still needs identity issuance, revocation, remote lease coordination, bounded per-device quotas, reviewed routing and DNS protection, real platform adapters, independently reviewed security and staging evidence. See [qualification](../security/fortiswire-qualification.md).
