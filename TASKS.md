# VPN engineering queue

- Start with the [agent guide](docs/FortisWire-agent-guide.md) for the current paths, evidence and implementation priorities.
- Repeat [the mixed throughput check](docs/benchmarks/duplex/README.md) on independent machines and verify multi-session TUN routing under sustained bidirectional load before considering deployment.
- [Current release gates](docs/security/fortiswire-qualification.md) • Prioritise remote identity issuance and revocation, bounded failure recovery, platform adapters, mixed duplex regression tests and independent review.
1. **Integration prerequisites.** Identify a dedicated staging pair and traffic generators. Capture redacted hardware/network inventory and authorised load limits. Use [the staging sequence](docs/deployment/vpn-lab.md). Port the lab scripts to pinned clean CI images if internal images are unavailable. Preserve isolation.
2. **Session viability.** Extend the [10,000-session baseline](docs/benchmarks/scale/README.md) and [lifecycle trials](docs/benchmarks/lifecycle/README.md) with multi-day churn, per-device credentials, per-socket accounting, sustained descriptor pressure and reconnect across hosts. Investigate the all-ready CPU regression. Compare a maintained DTLS 1.3 or QUIC DATAGRAM implementation for loss recovery, key lifecycle, metadata privacy and peak RAM. Require authenticated endpoint and version selection, no silent downgrade and adversarial tests. Avoid inventing cryptographic transforms.
3. **Control and transport.** Define attested credential issuance, revocation and lease-to-session binding with the Node OS owner. Specify pre-auth admission, rate and amplification limits, DPLPMTUD, congestion control, fair queueing, backpressure, timer wakeup and reconnect. Test authenticated rebinding and network changes. No arbitrary address learning from untrusted packets.
4. **Traffic policy.** Validate dual-stack, fragment/ICMP behaviour, TCP stalls, DNS leaks, NAT timeout, firewall isolation, quota enforcement and rollback in a dedicated routed network. No default route should change during tests. Preserve the production HTTPS-only default.
5. **Measurement.** Test A–M with independent clients, realistic traffic distributions, burst loss, churn, prolonged idle, simultaneous duplex and heavy-tailed demand. Gather IRQ and kernel CPU cost, hardware counters and electricity. Optimise native WireGuard first. Bypass requires a measured queue bottleneck. Retain scalar paths for sparse traffic.
6. **Assurance.** Extend corpus coverage, cross-library interoperability, unauthenticated load, truncation, replay window and counter boundaries. Run continuous fuzz and multi-day stress. Obtain independent crypto, systems, client and licence review. Resolve findings and retest.
7. **Clients and rollout.** Implement OS-specific adapters only against the reviewed contract. Benchmark mobile battery use and network switching. Rehearse rollback. Require separate explicit authorisation for a customer pilot.

## FortisWire retirement track

Follow the [dependency map](docs/deployment/fortiswire.md) before removing the legacy build. Next deliver the device credential and lease contract, reviewed remote activation and renewal, independently administered clients and the staging comparison. Keep legacy peer revocation operating until every lease is reconciled.

## Linux acceleration follow-up

Validate the [queue choices](docs/benchmarks/queues/README.md) at equal offered load on independent staging hosts. Extend the [drained group tests](vpn/tests/group.cpp) to continuous traffic and independent hosts. Measure loss during transition and bound failure detection time. Repeat the [encrypted segmentation trials](docs/benchmarks/udp-live/README.md) with asymmetric offloads, MTU changes and NIC loss. Keep the ordinary datagram path for sparse traffic and unsupported kernels.

The [bounded mixed turns](docs/benchmarks/duplex/README.md) passed both local throughput runs. Investigate duplex CPU per packet and mixed p99, repeat with reversed case order, and measure idle memory across many sockets. Keep cross-host operation gated on independent staging and review.
