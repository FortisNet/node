# FortisWire v1 and WireGuard retirement

**Lab only.** The Linux FortisWire data plane and the optional native HTTP node can both be built without WireGuard. They are separate programs. There is no public listener, device enrollment service for FortisWire, or production fallback path between them. The regular build still supports existing leases.

## Run the isolated experiment

Use the [lab prerequisites](../../vpn/README.md) on a disposable Docker machine. Run from the node checkout. Supply a new output directory. The local OpenSSL archive must already be present. Use `sh scripts/fetch-openssl.sh` if needed.

```sh
sh vpn/build-fortiswire.sh build/fortiswire-v1
sh vpn/tests/fortiswire.sh build/fortiswire-v1
make -f Makefile -f vpn/node.mk -j4 test-node-without-wireguard
```

The [package builder](../../vpn/build-fortiswire.sh) mounts only the VPN headers, source, Makefile and checksum-verified OpenSSL 3.5.10 archive as build inputs. It produces an executable, the OpenSSL licence, an ELF dependency list and SHA-256 checksums. It builds for the Linux architecture of the builder. The test verifies the checksums before copying the executable. The manifest detects accidental changes and carries no release signature.

The [test supervisor](../../vpn/tests/supervisor.cpp) requires an isolated Docker network, NET_ADMIN inside that namespace and the TUN device. It creates the two transient interfaces. It drops capabilities before executing the two roles. Each uses a separate working directory and role key. The lab shares a filesystem, disposable CA and test namespace. It provides no production key isolation.

The [worker executable](../../vpn/src/fortiswire.cpp) accepts `client`, `server` or `--version`. Both roles default to [automatic processing](../FortisWire.md). Use `--auto` to select it explicitly, `--scalar` for the original control or `--batch` for adaptive drains alone. Alternatively, `--segments` includes adaptive processing and enables [experimental Linux UDP segmentation](../benchmarks/udp-live/README.md) after peer verification. See [queue trials](../benchmarks/queues/README.md). It receives a nonblocking connected loopback UDP socket on descriptor 3, a nonblocking TUN device on 4 and a supervisor channel on 5. Both roles independently verify the certificate chain, role name, exact peer certificate and application protocol. Each signals readiness with R. The supervisor sends G only after both checks succeed. If either check fails, the supervisor closes the channels. Each process serves one peer for a maximum four-minute lease. Application traffic is limited to the two documentation addresses, inner IPv4 TCP and UDP, MTU 1,420, and the Balanced profile. The [group test](../../vpn/tests/group.cpp) also exercises a dated local grant and replacement at drained boundaries. The standalone executable has no automatic renewal, remote endpoints, NAT or system route management.

The [optional native build](../../vpn/node.mk) writes `build/without-wireguard/fortis_node`. A nonempty FORTIS_WIREGUARD_SOCKET causes startup failure. Six operations disappear from routing, OpenAPI, the HTML reference and explorer. The profile tests compare it with the regular binary over inherited loopback listeners. They check an existing dashboard fixture, legacy configuration rejection, the six missing routes and the remaining API inventory. No existing helper, peer record or firewall rule is modified.

## What still depends on WireGuard

| Component | Existing responsibility | Required before retirement |
|---|---|---|
| node/src/operations/operations_routes.cpp | Device authentication, enrollment, quota and revocation through the host helper | Versioned FortisWire credentials and leases, including authenticated device removal and operator denial |
| node-os/orchestrator/wireguard*.cpp | Peer state, admission, traffic stats and expiry | Reviewed FortisWire supervisor with persistent identity, address assignment, quotas and fail-closed restart |
| node-os/image/files/nftables.nft and image/kernel/config.x86_64 | Network isolation, forwarding policy and built-in WireGuard | Verify dual-stack isolation and leak prevention, then qualify an image without the kernel option and tools on every supported architecture |
| app-vpn/lib/Service/wireguard_enrollment.dart | Existing advanced enrollment client | Reviewed OS tunnel adapters, secure storage, renewal, roaming, DNS protection and reconnect |

Treat the current WireGuard device keys and the test X.509 certificates as distinct identities. No automatic conversion is implemented. Before deployment, complete the [remaining gates](../benchmarks/lifecycle/README.md), independently review the protocol and test a reversible opt-in migration on authorised staging hosts. Retain the current production build until all dependent clients have migrated, outstanding leases have been reconciled and rollback has been rehearsed. A separate authorised change is needed for any live cutover.
