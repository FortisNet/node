# FortisNet Node documentation

The [project README](../README.md) introduces the node and the
[FortisNet Blockchain vision](https://blockchain.fortisnet.io/). This
index covers the software in this repository and its Node OS integration.

[FortisWire protocol, Linux integration and automatic processing](FortisWire.md) describes the separate VPN laboratory.

## Build with the node

| Guide | What it covers |
| --- | --- |
| [API paths and service discovery](api-paths.md) | Versioning, operation naming, legacy paths, and the browser API explorer |
| [OpenAPI contract](../openapi.native.yaml) and [protobuf schemas](../proto/schema/) | HTTP operations and wire formats |
| [Service list and the node home page](node-home.md) | The service inventory, browser pages, and startup switches |
| [Sandboxed applications](sandbox-control.md) | The HTTP service, application routing, and the Node OS broker boundary |
| [Provider independence and data evidence](provider-evidence-plan.md) | Ethereum RPC fallback, data provenance, and the balance proof pilot |
| [Compatibility decisions](compat-decisions.md) | API and data behaviors that callers rely on |

## Operate a node

| Guide | What it covers |
| --- | --- |
| [Configuration](configuration.md) | Environment settings, service controls, and health checks |
| [Run the Node OS Docker lab](manual-docker-test.md) | Install and test a development build over HTTPS on a local host |
| [Native HTTPS](native-https.md) and [dashboard](node-dashboard.md) | Serving traffic and reading operational measurements |
| [Signed releases](releasing-node.md) | Build, review, sign, verify, and publish each architecture |
| [Native runtime](native-runtime.md) and [update handover](node-updates.md#update-handover) | What the executable expects from a host and how it hands off traffic |
| [WireGuard host setup](https://github.com/FortisNet/node-os/blob/main/docs/wireguard.md) | Enrollment, peer leases, and the Node OS Docker test |
| [Wallet continuity and recovery plan](https://github.com/FortisNet/node-os/blob/main/docs/wallet-recovery-plan.md) | Proposed failover, synchronization recovery, and host restore |

## Work on the code

| Guide | What it covers |
| --- | --- |
| [Architecture](architecture.md) | Components, request and price flows, asynchronous AI replies, storage, and security boundaries |
| [Caching](caching.md) | Request reuse, freshness, memory limits, and troubleshooting |
| [Error reporting](error-reporting.md) | What the public error board exposes and how failures are recorded |
| [Object model](object-model.md) and [C++ standards](cpp-standards.md) | Ownership, lifetimes, concurrency, and code conventions |
| [Verification](verification.md) and [sanitizers](sanitizers.md) | The full verification gate, focused developer checks, and sanitizer builds |
| [Contributing](../CONTRIBUTING.md) and [governance](../GOVERNANCE.md) | Change review, responsibilities, and release decisions |

## Release and deployment status

The node repository publishes signed standalone executables for x86-64
and ARM64. Node OS publishes disk and container images and orchestrator
packages. [Release ownership and verification](releasing-node.md#where-releases-belong)

On a managed host, check `/node.json` for the selected release and
`/api/v1` for the service inventory. An enabled service may still need
credentials, provider data, or a host helper. For example, sandbox
execution depends on the configured Linux broker. Production enrollment
also depends on the deployed platform policy and client validation.
[Open network and production work](../TODO.md)
