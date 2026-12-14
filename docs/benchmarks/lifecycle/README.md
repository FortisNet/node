# Session lifecycle and receive scheduling

**Release status remains blocked.** These are laboratory tests of local, previously authorised peers. The branch contains no deployable public VPN service.

[Measured results](summary.md) · [Churn data](churn.csv) · [Receiver data](dispatch.csv) · [Stress](stress.txt) · [TCP continuity](tcp.txt)

## Measurements

LinuxKit 6.12.5 ARM64, GCC 13.3 at -O3, builder image fortis-kernel-toolchain-qualification:20261202, system OpenSSL 3.0.13, connected loopback UDP, DTLS 1.2 AES-128-GCM. The [scale measurements](../scale/README.md) use a different library build. Keep results separate.

- **Idle and churn** at cefa40d. In each of three fresh processes, 512 simultaneous pairs shared two client certificates with the same subject and different keys. Every pair exchanged a verified packet, waited 60 seconds, exchanged another and renewed 16 times. A deliberately lowered process descriptor limit caused partial socket construction to fail before renewal. The test then restored the limit, checked cleanup and continued. Three open descriptors before setup, 1,027 while connected, three after revocation in every run. Peak RSS is the process high-water mark for both sides, excluding kernel socket memory. A rising high-water mark alone cannot diagnose a leak.
- **Dispatch** at 26279e8. The [driver](../../../vpn/bench/dispatch.cpp) queued one 256-byte packet per ready peer before starting the receive thread CPU clock. Each method checked identity, sequence and uniqueness. Ready slots rotated through the same 1,000 peers. Each size discarded 16 warmups, then timed 10,000, 1,000, 100 or 64 rounds. Each method ran in three fresh processes in alternating order. Poll scans the whole descriptor set, while epoll handles up to 32 events per turn. The latter reduced CPU for sparse loads and cost 4.8% more with every peer ready. One dense epoll trial took 88.6 ms versus 69.8 and 70.9 ms. This includes decryption and delivery validation. It excludes encryption, waiting for arrivals, handshake, TUN and WAN effects. Do not infer a server-wide speedup or choose an automatic switching threshold from these trials.
- **Parallel checks** at bc44cff. Four owner threads, 65 peers per thread and 32 rounds each verified 8,320 deliveries. A separate two-peer backlog case checked that the quiet peer was served in the first turn and that queued old traffic disappeared on replacement. Linux tests passed with ASan/UBSan, three TSan runs and 100,000 parser fuzz inputs. Native macOS transport tests passed. Additional Linux ASan/UBSan runs linked the pinned 3.5.10 static libraries. The libraries themselves were uninstrumented.
- **Stress** at 26279e8. Four workers each created 20,000 associations sequentially and sent 1,024 records per association, deliberately discarding 34 in each. The development shell wrapper was edited during an earlier run and failed after the executable finished. The recorded run repeated the full command on the stable wrapper with a successful exit.
- **TCP through TUN** uses a pinned client certificate on the Linux receiver, a fresh DTLS association halfway through each transfer and the same application connection. Three runs verified every byte of 1 MiB in each direction. The lab pauses both pumps during handover. There is no distributed handover agreement or proof of lossless operation during a network interruption. The separate six-profile UDP TUN matrix also completed.

## Reproduction

From node with the [lab prerequisites](../../../vpn/README.md), run the following in an isolated environment. The churn command takes over three minutes. Keep the checkout stable until every process exits.

```sh
set -eu
out=$(mktemp -d)
sh vpn/lab.sh test
sh vpn/lab.sh asan
sh vpn/lab.sh tsan
sh vpn/lab.sh fuzz
sh vpn/lab.sh stress
sh vpn/lab.sh churn > "$out/churn.csv"
sh vpn/lab.sh dispatch > "$out/dispatch.csv"
python3 -B vpn/bench/test_lifecycle_report.py
python3 vpn/bench/lifecycle_report.py "$out"
```

On the disposable Docker test machine only, run `sh vpn/bench/run-tun.sh tcp` three times and `sh vpn/bench/run-tun.sh matrix` once. These wrappers grant network administration inside the private namespace. The macOS check is `sh vpn/tests/macos.sh`.

## Remaining release gates

| Gate | Evidence still needed |
|---|---|
| Public admission | A reviewed handshake and address validation design, bounded unauthenticated work, amplification limits and recovery under overload. The current receiver starts after authentication. |
| Identity and renewal | Attested issuance and revocation, unique device identities, distributed failover, coordinated handover deadlines, key rotation and failure recovery. |
| Networking | Loss, delay, path MTU, backpressure, roaming, dual stack, DNS and leak protection, per-tenant isolation and rollback. |
| Capacity | Independent authorised servers, matched native WireGuard workloads, multi-day load, churn, memory and socket pressure. |
| Review and deployment | Independent protocol, implementation and client review, verified remediation and explicit pilot approval. |

See [staging requirements](../../deployment/vpn-lab.md) and the [engineering queue](../../../TASKS.md).
