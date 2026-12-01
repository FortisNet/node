[![FortisNet](docs/assets/fortisnet-lockup-black.svg)](https://fortisnet.io)

> *People and AI agents will work across borders, services and networks.
> They need a shared foundation for identity, resources, value and
> verifiable results. FortisNet is building toward that foundation.*

# FortisNet Node

The server that FortisNet wallets and applications connect to: one static
C++23 program with its own HTTPS, storage and device authentication. It
serves prices, token and address views across many blockchains, wallet
synchronization, news and asynchronous AI conversations.

[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![CodeQL](https://github.com/FortisNet/node/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/FortisNet/node/actions/workflows/codeql.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/FortisNet/node/badge)](https://scorecard.dev/viewer/?uri=github.com/FortisNet/node)

> **Status: development.** The current focus is a stable wallet API and
> predictable updates through Node OS. See the
> [release and deployment status](#release-and-deployment-status).

**To run a node, you do not build this repository.** Use
[FortisNet Node OS](https://github.com/FortisNet/node-os): a disk image and
container images that install, update and recover the node for you. This
repository is for people who want to read, build or change the node itself.

## How the two repositories fit together

| Repository | What it is |
| --- | --- |
| **FortisNet/node** (this one) | The node program: the API, storage, providers, authentication |
| [FortisNet/node-os](https://github.com/FortisNet/node-os) | The system around it: images, the orchestrator that installs and updates the node, certificates, and verification of signed node releases |

A release of the node is a static executable for each of x86-64 and ARM64,
with a manifest that names its hash. The protected signing workflow in
this repository signs each manifest. Node OS verifies the release when
building an image and again before installing it on a host.
[Node updates](docs/node-updates.md)

**Release ownership.** Publish standalone node binaries, their manifests
and signatures, and the signed `node-channel-stable` and
`node-channel-edge` indexes only in
[FortisNet/node Releases](https://github.com/FortisNet/node/releases).
For example, node version `0.0.2` is tagged `0.0.2` here.
`FortisNet/node-os` publishes Node OS images and orchestrator packages.
Those images may bundle a verified node from this repository.
[Publication rules and verification](docs/releasing-node.md#where-releases-belong)

## Quick start

You need a C++23 compiler, `make` and Python 3. Clang 18
with libc++ and GCC 13 with libstdc++ are the verified Linux toolchains;
Apple Clang works for development on macOS.

```sh
make -j4
mkdir -p data
FORTIS_KV_DIR="$PWD/data" NODE_ENV=development ./build/fortis_node 8080
```

In another terminal:

```sh
curl --fail http://127.0.0.1:8080/healthz
curl --fail http://127.0.0.1:8080/statusz
```

Open `http://127.0.0.1:8080/` for the node's home page, `/dashboard` for
live measurements and `/docs` for the API reference. The current default
service switches are in [native_config.h](src/config/native_config.h).
Read the running node's service state at `/node-services.json`. A protected
route such as `/api/v1/prices/spot` returns 401 without a device credential.

Never commit `.env` files, provider keys, device credentials, stores or
backups. Use a data directory of its own for development: a lock stops two
processes from opening the same store.

## What the node does

| Area | What it provides |
| --- | --- |
| **Prices** | Spot prices, history and OHLC for coins and tokens, cached and shared between clients. A price that cannot be obtained is reported as missing, never as zero |
| **Tokens and addresses** | Token pages, search, balances, transfers and transactions across the supported networks |
| **Wallet synchronization** | Durable, device-authenticated synchronization of wallet state |
| **News and media** | A feed assembled from public sources, with reactions |
| **AI conversations** | Messages are saved first and answered in the background; a reply survives a restart |
| **Devices** | Enrollment, key rotation and revocation, with Apple and Android attestation |
| **Operations** | Health, status, a public error board, a dashboard and metrics, all without third-party scripts |

## API path convention

Use `/api/v1/{service-id}/{resource}` for mobile and other API clients.
Use lower-case, hyphen-separated names and plural collection names. For
example, `POST /api/v1/ai/conversations/{id}/messages` adds a message.
`GET /api` lists supported versions, `GET /api/v1` lists the node's
services, and `GET /api/v1/ai` lists the operations enabled on this node.
Open `/ai` in a browser to see what the AI service does and which models
are configured. Each of the eight services has a page that links to its
section in the API reference, such as `/docs#service-ai`. If a service
is off, its API index and browser page remain available and calls to its
operations return 404.
Existing `/v1/…` paths continue as aliases. Breaking changes get a new
major path. [Full API path rules and service directory](docs/api-paths.md)

The API is described by [contracts/openapi.base.yaml](contracts/openapi.base.yaml),
[openapi.native.yaml](openapi.native.yaml) and the schemas in
[proto/schema/](proto/schema). The node serves the compiled reference at
`/docs`.

When the host enables the WireGuard pilot, `POST /api/v1/wireguard/peers`
lets a device claim a lease for its public key. The node authenticates the
device and applies application enrollment policy. When the host delegates
peer management, the application can create and remove leases and replace a
client key by removing the previous lease and requesting a new one. Node OS
owns the kernel tunnel, stored leases, traffic limits, and the public
`/wireguard` dashboard.
[WireGuard host setup and Docker test](https://github.com/FortisNet/node-os/blob/main/docs/wireguard.md)

## Architecture

| Component | Responsibility |
| --- | --- |
| `src/app` | Configuration, dependency composition, worker ownership and ordered shutdown |
| `src/http`, `src/codec` | Bounded HTTP/HTTPS, JSON and protobuf serialization, and the node's date, case, URL and pattern rules |
| `src/storage` | Checksummed append-only KV transactions, recovery, expiry and compaction |
| `src/auth` | Device enrollment, rotation, revocation and attestation |
| `src/networks`, `src/chains`, `src/wallet` | Network catalog, chain adapters, address views and wallet synchronization |
| `src/providers`, `src/prices` | Shared upstream pacing, coalescing, spot/history caches and coverage |
| `src/discovery`, `src/tokens` | Market discovery and token views |
| `src/news`, `src/ai`, `src/exchange` | News/media, durable AI jobs and exchange integrations |
| `src/operations` | Health, metrics, public status/error pages and diagnostic persistence |
| `src/base`, `src/crypto` | Ownership, concurrency and cryptographic glue |
| `src/security` | Redaction of secrets from diagnostic and AI text |
| `contracts`, `proto/schema` | Project-owned generator inputs and wire schemas |
| `tests`, `scripts` | Native units, independent replays, analysis and build/deployment tools |


[sources.mk](sources.mk) lists every source file and the component it
belongs to. Dependencies between components go one way, and
`make check-layers` enforces it. [docs/architecture.md](docs/architecture.md)
describes the design in full.

### A request

```mermaid
flowchart TD
    Wallet[Wallet application] -->|HTTPS| Ingress[Bounded Mbed TLS ingress]
    Ingress --> Router[C++ HTTP router]
    Router --> Policy[Device authentication and quotas]
    Policy --> Services[Domain services]
    Services <-->|Durable reads and writes| Storage[(Mounted KV storage)]
    Services --> Coordinator[Provider coordinator]
    Coordinator <-->|Bounded upstream requests| Providers[Blockchain RPCs and provider APIs]
    Services --> Encoder[JSON or protobuf]
    Encoder --> Wallet
    Services -.->|Redacted operational failures| Errors[Bounded error board]
    Errors -->|Persist summaries| Storage
    Errors --> Diagnostics[Public /errors and /errorsz]
    Router --> Public[Health and diagnostics handlers]
    Public --> Diagnostics
```


### Caching

The node reuses service data while it handles a live request. For example,
an authenticated spot-price request can reuse a stored quote for the
requested asset and currency. The node still checks access and builds the
response for that request. Quotes are stored on the persistent volume. The
optional split price store adds a bounded in-memory quote table, which
fills again after a restart.
The node sweeps expired quote copies every five seconds and frees empty
groups. Set the maximum RAM lifetime with
`FORTIS_PRICE_MEMORY_CACHE_MAX_AGE_SECONDS` (default 60 seconds).
Node housekeeping also clears expired provider responses and
authorization state on their respective deadlines.

Node OS has its own HTTPS maintenance cache. It can replay a fresh copy of
one public feature document briefly during an update or rollback. During
normal operation, the node accepts HTTPS directly from the host's
listening socket. Wallet requests and AI conversations use the live API.
The host's three-second lifetime and memory ceiling apply to its maintenance
cache. The node's internal caches have their own limits.
[Caching flows, freshness, memory limits, and troubleshooting](docs/caching.md)

### A price

Fresh cache entries avoid an upstream request. Stale entries can be served with
an explicit stale flag while a shared refresh runs. Cold or expired entries use
bounded provider work; failures preserve explicit missing/stale semantics.

```mermaid
flowchart TD
    Request[Authenticated price IDs and fiat] --> Parse[Validate and canonicalize IDs]
    Parse --> Cache{Spot cache state}
    Cache -->|Fresh| Response[Encode prices, missing and invalid IDs]
    Cache -->|Stale| Stale[Return a quote marked stale]
    Stale --> Response
    Stale -.->|Revalidate in background| Owner[Shared provider owner]
    Cache -->|Missing or expired| Owner
    Owner --> Lane[Provider coordinator and upstream fetch]
    Lane -->|Valid provider answer| Store[Commit cache and price-series updates]
    Store --> Response
    Lane -->|Fetch failure| Fallback[Marked stale floor or explicit missing ID]
    Fallback --> Response
    Warmer[Core snapshot and configured popularity warmers] --> Owner
```


### An AI reply

HTTP 201 acknowledges a persisted user turn and pending work. The wallet reads
history to observe the eventual assistant reply or a durable failure status.
Pending work can recover after a restart.

```mermaid
sequenceDiagram
    participant Wallet
    participant API as C++ conversation API
    participant KV as Durable KV storage
    participant Worker as Background AI worker
    participant Provider as AI provider
    Wallet->>API: Submit user message and client message ID
    API->>KV: Persist user turn and pending job
    KV-->>API: Commit succeeds
    API-->>Wallet: HTTP 201: saved message acknowledgement
    Worker->>KV: Claim pending job and load context
    Worker->>Provider: Generate reply with a bounded deadline
    alt Valid provider reply
        Provider-->>Worker: Reply
        Worker->>KV: Save assistant reply and completion status
    else Provider error or malformed reply
        Provider-->>Worker: Failure
        Worker->>KV: Save durable failure status
        Note over Worker,KV: Report a redacted operational error
    end
    Wallet->>API: Poll conversation history
    API->>KV: Read messages and job status
    KV-->>API: Persisted result
    API-->>Wallet: History with reply-status headers
```


## How it is kept safe

- **Bounded everywhere.** Requests, responses, queues, caches and upstream
  calls all have explicit limits; the HTTP and TLS code is the node's own
  and small enough to test exhaustively.
- **Devices are authenticated.** Protected routes need a credential issued
  at enrollment; quotas apply per device.
- **Storage that survives a crash.** Checksummed, append-only transactions
  with recovery, expiry and compaction.
- **Errors are public, data is not.** `/errors` shows stable codes and
  counts. It never shows wallet contents, AI messages, credentials or raw
  upstream answers.
- **Hardened static builds.** A release is one static, position-independent
  program; the compiler flags of every source file are audited before a
  release is accepted.
- **Run without privileges.** Node OS runs the node as an ordinary user in
  its own container, with a read-only filesystem and a system call filter.

To report a vulnerability, see [SECURITY.md](SECURITY.md).

## Verifying a change

```sh
make verify
```

This is the gate, and it runs in a container it builds itself, so Docker
must be running. It builds with Clang and GCC with warnings as errors, runs
the Clang Static Analyzer, clang-tidy and Cppcheck, then every unit test
with both compilers, the checks against the answers pinned in `tests/corpus`
and the HTTP and TLS replays. The result is
`build-verify/report.json`: every stage must pass and `inputs_unchanged`
must be true. `make lean-verify` is a quicker subset for small changes.

For a focused developer check, use `make dev-check AREA=docs`, `AREA=routes`,
or `AREA=runtime`. To review a page in your browser, use
`make dev-check AREA=preview`. The Docker preview starts with an empty data
directory and prints a local URL. [Developer checks](docs/verification.md#focused-developer-checks)
[docs/verification.md](docs/verification.md) has the details, and
[docs/sanitizers.md](docs/sanitizers.md) the sanitizer builds.

## Building a release

In `FortisNet/node`, push an annotated version tag for a commit on `main`.
Use a bare tag such as `0.0.2`.

```sh
git fetch origin main --tags
git tag -a 0.0.2 origin/main -m "FortisNet Node 0.0.2"
git push origin refs/tags/0.0.2
```

GitHub Actions verifies and builds for x86-64 and ARM64, uploads the two
executables and manifests to a draft release, and starts the signing
workflow on `main`. A reviewer approves signing and publication. A second
reviewed workflow publishes the signed channel index that Node OS reads for
automatic updates. Publish standalone node assets in `FortisNet/node`.

The [`release/` directory](release/) holds the
[release verification public key](release/release-public.pem). Both signing
workflows check that the existing private key in the GitHub environment
secret `release-signing` → `RELEASE_SIGNING_KEY` matches that public key.
Node OS images carry the same public key to verify downloads. Keep the
private key in the environment secret and its offline backup.

For a local build, run `make lean-verify` and
`make native-release VERSION=0.0.2`. See the
[release guide](docs/releasing-node.md) for key setup, approval, download
verification, and image pinning.

New release manifests request host interface 2 for private readiness before
public activation. For a host that still offers interface 1, build with
`FORTIS_RELEASE_HOST_INTERFACE=1 make native-release VERSION=1.2.3`.
[Update handover](docs/node-updates.md#update-handover)

To make a build selectable by commit on Node OS, build from a clean commit
on `main` with `VERSION="commit-$(git rev-parse HEAD)"` and send it through
the signing workflow. The signed manifest records the full source commit.
On Node OS, use `fortis update-commit SHA`, or enter `commit:SHA` under
**Actions → Update** in the console. [Commit release instructions](https://github.com/FortisNet/node-os/blob/main/docs/releases.md#install-a-build-by-git-commit)

## Configuration

The node reads its environment at startup and keeps the configuration in
memory for the life of the process. On Node OS, `fortis env set` and
`fortis env unset` restart a running node when an override changes.
A stopped node applies the change at its next start.
[Node OS environment management](https://github.com/FortisNet/node-os/blob/main/docs/operating.md#node-environment-settings)

The startup defaults are in
[src/config/native_config.h](src/config/native_config.h), and
[src/config/native_config.cpp](src/config/native_config.cpp) validates
overrides. The architecture guide links to the code for
[request and router limits](docs/architecture.md#42-admission-and-dispatch). Configure and test the Ethereum balance pilot with the
[provider evidence operator guide](docs/provider-evidence-plan.md#operator-setup).

| Setting | Purpose |
| --- | --- |
| `FORTIS_KV_DIR` | Directory of the persistent store |
| `NODE_ENV`, `ATTESTATION_MODE` | Deployment mode and the device attestation policy |
| `FORTIS_ANDROID_ATTESTATION_REQUIRED`, `FORTIS_APPLE_ATTESTATION_REQUIRED`, `FORTIS_DESKTOP_ATTESTATION_REQUIRED` | Set verification requirements per platform. Review these alongside `NODE_ENV` and `ATTESTATION_MODE` |
| `FORTIS_NATIVE_PRICE_ROUTE_CANARY` | Set `0` to disable Price discovery |
| `FORTIS_PRICE_SNAPSHOT_ENABLED=1` | Enable the shared price snapshot for default wallets |
| `FORTIS_SPLIT_PRICE_STORE=1` | Keep prices in a store of their own |
| `FORTIS_CA_BUNDLE_PATH` | Trusted certificate authorities for upstream calls |
| `FORTIS_COINGECKO_API_KEY_FILE`, `COINGECKO_TIER` | Price provider credential file and tier |
| `FORTIS_ETHEREUM_RPC_PROFILE_FILE` | Ordered HTTPS providers for Ethereum mainnet balance reads |
| `FORTIS_ETHEREUM_CHECKPOINT_FILE` | Independently validated finalized header for native ETH proof requests |
| `FORTIS_NATIVE_AI_CANARY` | Set `0` to disable AI models and conversation routes |

For a standalone node, add `--disable-service ID` before the port in the
startup command. For example, `./build/fortis_node --disable-service ai 8080`
starts the node with AI off. On Node OS, run `fortis service off ai` or
`fortis service on ai`. Node OS saves the setting, restarts a running node
if needed, and publishes the node's report in `/node.json`. Disabled routes
return 404. [Service IDs, settings, and routes](docs/node-home.md#service-list)

Use `/healthz` for process health, `/statusz` for a summary and `/errors`
for public failures. On Node OS, `/firewall` shows masked request volumes,
audit drops, early refusals, and host connection counters. Host administrators
can use `fortis firewall` to inspect recent requests by source IP. [Firewall guide](https://github.com/FortisNet/node-os/blob/main/docs/firewall.md)

Provider key files, and any backup that contains them, are secrets.

## Documentation

| | |
| --- | --- |
| [docs/architecture.md](docs/architecture.md) | The design: components, request flow, storage, providers, boundaries |
| [docs/object-model.md](docs/object-model.md) | Ownership, lifetimes and concurrency of the main objects |
| [docs/cpp-standards.md](docs/cpp-standards.md) | The C++ conventions the code keeps |
| [docs/verification.md](docs/verification.md) | The gate, stage by stage |
| [docs/native-https.md](docs/native-https.md) | The node's own HTTPS |
| [docs/native-runtime.md](docs/native-runtime.md) | Release builds and what the node expects from its host |
| [docs/releasing-node.md](docs/releasing-node.md) | Define a node version, build it, get it signed, and publish it to the stable channel |
| [docs/manual-docker-test.md](docs/manual-docker-test.md) | Run Node OS locally, install a node built from source, and check it over HTTPS |
| [docs/api-paths.md](docs/api-paths.md) | API versioning, service directories and canonical paths |
| [docs/node-home.md](docs/node-home.md) | Node services, startup switches, and the service report |
| [docs/node-updates.md](docs/node-updates.md) | How a running node is updated |
| [docs/caching.md](docs/caching.md) | HTTPS handover, service caches, freshness, memory limits, examples, and troubleshooting |
| [docs/provider-evidence-plan.md](docs/provider-evidence-plan.md) | Ethereum RPC fallback configuration, data provenance, and the balance proof pilot |
| [Wallet continuity and recovery plan](https://github.com/FortisNet/node-os/blob/main/docs/wallet-recovery-plan.md) | Proposed wallet failover, sync recovery and host restore |
| [TODO.md](TODO.md) | Deferred network, release and platform work |
| [docs/error-reporting.md](docs/error-reporting.md) | What the public error board shows, and what it never shows |
| [docs/compat-decisions.md](docs/compat-decisions.md) | Compatibility decisions the API keeps |
| [docs/](docs) | Everything else: prices, storage, dashboard, budgets |

## Release and deployment status

This repository publishes the signed node artifact with its source commit and
digest. See [building a release](#building-a-release) for the verification
gate and commit-based updates. Check the running host's `/node.json` for
the selected release and `/api/v1` for its enabled services. An enabled
service can still be missing provider configuration or data.

The current development profile and open production work are described in
[TODO.md](TODO.md). Production enrollment depends on both the deployed
platform policy and validation with the wallet clients that use it.

## Contributing

Changes are welcome. The `main` branch is protected and every change to it
requires a reviewed pull request. See [CONTRIBUTING.md](CONTRIBUTING.md)
for build and verification steps and [GOVERNANCE.md](GOVERNANCE.md) for
review responsibilities. Please read the [code of conduct](CODE_OF_CONDUCT.md).

## License

[Apache License 2.0](LICENSE). Third-party code and its licenses are listed
in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

[FortisNet](https://fortisnet.io) | [Blockchain](https://blockchain.fortisnet.io) | [XFN](https://token.fortisnet.io) | [Wallet](https://wallet.fortisnet.io)
