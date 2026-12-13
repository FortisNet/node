# Historical discovery • 13 December 2026

These discovery notes predate removal. See the [current integration](../deployment/fortiswire.md).

Inspected node 232b631, sibling node-os b77edb79612221536d971ea7d69d39f5de9b7e6c and the local app-vpn preview. Paths outside node are relative to the FortisNet workspace.

```
device → HTTPS → node handle_wireguard_peer → Unix control socket → Node OS lease helper
                                                                       ↓ wg + nft
client → encrypted UDP → Linux WireGuard → source policy → private HTTPS or opt-in IPv4 exit
```

- [Operations](../../src/operations/operations_routes.cpp) authenticates and applies device policy. request_wireguard waits at most 750 ms for an answer through a bounded gate. This is control traffic. Optimising it cannot accelerate bulk forwarding.
- [Node OS](https://github.com/FortisNet/node-os/tree/b77edb79612221536d971ea7d69d39f5de9b7e6c) uses a custom Linux image with its own init, packaging and C++ orchestrator. See image/kernel/fortis-init.cpp, image/kernel/config.x86_64 (6.18.66), orchestrator/wireguard.cpp, wireguard_leases.cpp and docs/wireguard.md. The VM config enables WIREGUARD, NETFILTER, NF_NAT, XDP_SOCKETS, TUN, IO_URING and CRYPTO_AES_NI_INTEL. Containers use the host kernel. Kernel options alone establish neither runtime permissions nor acceleration.
- Host helper owns keys, delegated or operator approval, expiring leases and enforcement. WireGuard defaults off. HTTPS-only leases must never imply exit rights. Existing tests include tests/wireguard_gate_test.cpp, incoming_https_test.py and node-os/tests/wireguard_smoke.py. The gate unit test passed locally. No live host smoke test.
- app-vpn/README.md describes a simulated Flutter UI. FLUTTER_CLIENT_PLAN.md targets native WireGuard backends. No independent C++ packet engine was present in this checkout.
- Local build host Apple M3 Max, 16 logical CPUs, 64 GiB, AES and PMULL via sysctl. Linux lab is Docker LinuxKit 6.12.5 ARM64, 8 CPUs, AES, PMULL, ASIMD. It exposes only synthetic local traffic. No target host identified. CPU model, AES-NI/VAES, NUMA, queues, RSS, MTU, IRQ mapping, offloads, sustainable rates and energy on deployment hardware remain unknown.
- On an authorised staging host record kernel, CPU flags, affinity, NUMA, frequency governor, interface MTUs, driver and queue/offload summaries before loading it. Redact identifiers and omit keys and endpoints. Use independent traffic generators on both sides of the gateway and preserve existing policy.
