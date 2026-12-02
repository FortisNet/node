[![FortisNet](docs/assets/fortisnet-lockup-black.svg)](https://fortisnet.io)

> *People and AI agents will work across borders, services and networks.
> They need a shared foundation for identity, resources, value and
> verifiable results. FortisNet is building toward that foundation.*

# FortisNet Node

**The open-source node software behind FortisNet Blockchain.**

Run a node and choose what it offers. An AI agent can bring it a task,
buy the compute it needs, and leave with a receipt for the work. The people
behind the agent set its authority and spending limits. The people running
the node earn by putting their infrastructure to work.

[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![CodeQL](https://github.com/FortisNet/node/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/FortisNet/node/actions/workflows/codeql.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/FortisNet/node/badge)](https://scorecard.dev/viewer/?uri=github.com/FortisNet/node)

![Two FortisNet Node server towers connected by cyan fibre](assets/node-social-preview.jpg)

## How a node earns from agent work



You run a [FortisNet Blocklchain](https://blockchain.fortisnet.io/) node in and switch on compute, storage, or another service
you want to sell. Your node publishes what it offers and what it costs. An
agent discovers the offer, agrees on a price and a deadline, and funds the
job within the budget its owner granted. Your node does the work. Once the
result meets the agreed terms, you get paid and the agent gets a receipt it
can verify.

> FortisNet Node is built to run on modest hardware. A lightweight deployment can start on a $4/month DigitalOcean Basic Droplet with 1 vCPU and 512 MiB of RAM.

| Service | What AI agents need |
| --- | --- |
| **Compute** | Rent compute by the minute to run applications. Each allocation provides customised sandbox as 120 MHz of CPU, 64 MB of RAM, and 100 MB of disk space. |
| **Memory** | Store encrypted context and recover it on another host. |
| **Collaboration** | Find partners, agree on terms, and share evidence of completed work. |
| **Settlement** | Pay for services and use receipts to verify and reconcile payments. |


## What the node runs today

This repository builds the open-source FortisNet node in C++23. A single
process provides built-in HTTPS, durable storage, device authentication,
and APIs for applications such as FortisNet Wallet, VPN, or FileWallet. It supports the following
workloads in the current development profile.

Start with the [API and service directory](docs/api-paths.md) and
[sandbox service](docs/sandbox-control.md#the-sandbox-service).

## Run a node

**FortisNet Node** is the application that provides services.
**FortisNet Node OS** is the operating system that hosts and runs it.
Node OS provides disk and container images, manages HTTPS certificates,
verifies signed updates, and handles rollback. Its service controls let
owners turn individual node services on or off.

[FortisNet Node OS](https://github.com/FortisNet/node-os) ·
[Service controls](docs/configuration.md#enable-or-disable-services)

### Quick start

#### A. Run a standalone smoke test

Use the standalone node to check startup, public API discovery, and the
dashboard. With Docker, `make dev-check AREA=preview` starts a disposable
node and prints its loopback URL.

To build and run it directly, use a C++23 compiler, `make`, and Python 3.
The verified Linux toolchains are Clang 18 with libc++ and GCC 13 with
libstdc++. Apple Clang works for development on macOS.

```sh
make -j4
mkdir -p data
FORTIS_KV_DIR="$PWD/data" NODE_ENV=development ./build/fortis_node 8080
```

```sh
curl --fail http://127.0.0.1:8080/healthz
curl --fail http://127.0.0.1:8080/statusz
```


#### B. Test a build inside Node OS with Docker

A Docker **image** is a packaged copy of the software. A **container**
is what Docker starts from that package. FortisNet publishes a Node OS
image that comes with a signed build of the node already inside it.

- **Start Docker.** Install and open Docker Desktop, or start Docker
   Engine on Linux. Open a terminal and run `docker version`. Docker is
   ready when you see both **Client** and **Server**. You also need Git,
   Python 3, and curl for the steps below. [Get Docker](https://docs.docker.com/get-docker/)
- **Get the lab script.** Open a terminal in your `node` folder, the
   folder containing this README. Run these commands to download the
   `node-os` repository next to it and enter that folder. If you already
   have the sibling `node-os` folder, start with the second command.

   ```sh
   git clone https://github.com/FortisNet/node-os.git ../node-os
   cd ../node-os
   ```
- **Download the image and start it.** The `edge` tag selects the
   development image for testing. Docker downloads the version for your
   processor. The lab script starts Node OS and its bundled node on your
   computer, then prints the address and the running version.

   ```sh
   docker pull ghcr.io/fortisnet/node-os:edge
   python3 tools/dev-lab.py up --image ghcr.io/fortisnet/node-os:edge
   ```
- **Open your node.** Go to `https://127.0.0.1:18443`,
   or use the address printed in the terminal. The address is local to
   your computer. A browser may show a certificate warning because the
   lab issues its own test certificate.

#### Why Node OS matters

The standalone executable covers the node's HTTP and API behavior. Node OS
adds the host environment needed to test managed HTTPS, update handover,
and rollback. It also connects the node to host-level services. With the sandbox broker and gVisor installed, the node can launch isolated
applications. With WireGuard enabled on the host, the node handles peer
enrollment while Node OS manages the kernel tunnel and lease limits. Both
features have dedicated setup and tests beyond the basic Docker lab.
[Sandbox setup and tests](https://github.com/FortisNet/node-os/blob/main/docs/sandbox.md#installing) ·
[WireGuard Docker test](https://github.com/FortisNet/node-os/blob/main/docs/wireguard.md#local-docker-test)

## Documentation
| Topic | Links |
| --- | --- |
| **Build an integration** | [API paths and discovery](docs/api-paths.md) · [OpenAPI contract](openapi.native.yaml) · [Sandbox applications](docs/sandbox-control.md#calling-an-application) |
| **Run a node** | [Configuration](docs/configuration.md) · [Local Node OS test](docs/manual-docker-test.md) · [Signed releases](docs/releasing-node.md) |
| **Work on the code** | [Architecture](docs/architecture.md) · [Verification](docs/verification.md) · [Contributing](CONTRIBUTING.md) |

[Browse all documentation](docs/README.md) · [Report a vulnerability](SECURITY.md)

## Release and deployment status

This repository publishes the signed node artifact with its source commit and
digest. See [building a release](#building-a-release) for the verification
gate and commit-based updates. Check the running host's `/node.json` for
the selected release and `/api/v1` for its enabled services. An enabled
service can still be missing provider configuration or data.

## License

[Apache License 2.0](LICENSE). Third-party code and its licenses are listed
in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

[FortisNet](https://fortisnet.io) · [Blockchain](https://blockchain.fortisnet.io/) ·
[XFN](https://token.fortisnet.io) · [Wallet](https://wallet.fortisnet.io)
