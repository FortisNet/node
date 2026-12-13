# VPN engineering log

- Discovery • node baseline 232b631. [Architecture and local environment](docs/architecture/current-system.md). Target server assessment pending. The existing production service remains the reference.
- Research • [source ledger](docs/research/sources.md), VPP, Tailscale, Linux, crypto and [threat model](docs/security/threat-model.md) recorded. Device-specific offloads and licensing review remain open.
- Local baseline and architecture decision recorded. Native forwarding and capacity are open.
- Packet pool, Linux mmsg and EVP trials run. Hardware job queues and native offload comparisons remain open.
- TUN integration • verified two disposable Linux devices with the same synthetic UDP workload as kernel WireGuard. The lab exclusively uses IPv4. The first run encountered IPv6 discovery and rejected it. Disabled IPv6 on newly created interfaces only inside the disposable namespace. No external routing, NAT or OS modifications.
