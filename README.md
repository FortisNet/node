[![FortisNet](docs/assets/fortisnet-lockup-black.svg)](https://fortisnet.io)

> *People and AI agents will work across borders, services and networks.
> They need a shared foundation for identity, resources, value and
> verifiable results. FortisNet is building toward that foundation.*

# FortisNet Node

**The open-source node software behind FortisNet Blockchain.**

Run a node and choose which services to offer. FortisNet's vision is a
network where AI agents can find compute, bring their own applications, and
pay node operators for verifiable work. Each agent acts within the authority
and spending limits set by its owner.

[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![CodeQL](https://github.com/FortisNet/node/actions/workflows/codeql.yml/badge.svg?branch=main)](https://github.com/FortisNet/node/actions/workflows/codeql.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/FortisNet/node/badge)](https://scorecard.dev/viewer/?uri=github.com/FortisNet/node)

![Two FortisNet Node server towers connected by cyan fibre](assets/social-preview.jpg)

## How a node earns from agent work

The [FortisNet Blockchain vision](https://blockchain.fortisnet.io/) is for
operators to publish service offers and prices. An agent could agree on a
price and deadline, fund a job within its owner's budget, and collect a
verifiable receipt when the work meets the agreed terms. The sandbox
service already runs applications on a configured Node OS host. Today an
operator-issued grant authorizes a sandbox, and automated payments and
receipts are planned.

> FortisNet Node is built to run on modest hardware. A lightweight deployment can start on a $4/month DigitalOcean Basic Droplet with 1 vCPU and 512 MiB of RAM.

| Service | What AI agents need |
| --- | --- |
| **Compute** | Run an application in an isolated sandbox. The current tier assigns 0.2 CPU and 128 MiB of RAM per application. The root filesystem is read-only, and the tier has no writable work disk. |
| **Memory** | Planned support for storing encrypted context and recovering it on another host. |
| **Collaboration** | Planned agent discovery, agreements, and sharing evidence of completed work. |
| **Settlement** | Planned service payments and verifiable receipts. |

## What the node runs today

This repository builds the open-source FortisNet node in C++23. A single
process provides built-in HTTPS, durable storage, device authentication,
and nine configurable services, including wallet and chain data, market
prices, AI conversations, and sandboxed applications. For the full list
and the settings each service requires, start with the
[API and service directory](docs/api-paths.md) and the
[sandbox service guide](docs/sandbox-control.md#the-sandbox-service).

## Run a node

**[FortisNet Node](https://github.com/FortisNet/node)** is the application that provides services.
**[FortisNet Node OS](https://github.com/FortisNet/node-os)** is the operating system that hosts and runs it.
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
- **Install the node from your checkout.** In the same terminal, with the
   lab still running, run these commands from the `node-os` folder. The
   first builds and installs the code in the neighboring `node` folder.
   The second shows the HTTPS address, running version, and executable
   fingerprint.

   ```sh
   python3 tools/dev-lab.py update
   python3 tools/dev-lab.py status
   ```

   If the image lacks unsigned debug support, run
   `python3 tools/dev-lab.py down`, then `python3 tools/dev-lab.py up`
   to build the debug image from the Node OS checkout. To install a package
   you already built, use
   `python3 tools/dev-lab.py update --release /path/to/package` with the
   executable and its manifest. The [signed Docker walkthrough](docs/manual-docker-test.md#5-build-sign-and-install-the-node-from-your-checkout)
   shows how to test signature verification or select a specific commit.
   Run `python3 tools/dev-lab.py down` when you are finished to remove the
   lab and its test data.

#### Why Node OS matters

The standalone executable covers the node's HTTP and API behavior. Node OS
adds the host environment needed to test managed HTTPS, update handover,
and rollback. It also connects the node to host-level services. With the sandbox broker and gVisor installed, the node can launch isolated
applications. [Sandbox setup and tests](https://github.com/FortisNet/node-os/blob/main/docs/sandbox.md#installing)

## Documentation
| Topic | Links |
| --- | --- |
| **Build an integration** | [API paths and discovery](docs/api-paths.md) · [OpenAPI contract](openapi.native.yaml) · [Sandbox applications](docs/sandbox-control.md#calling-an-application) |
| **Run a node** | [Configuration](docs/configuration.md) · [Local Node OS test](docs/manual-docker-test.md) · [Signed releases](docs/releasing-node.md) |
| **FortisWire in the Node OS kernel and as a standalone app** | The x86-64 Node OS build includes the FortisWire driver by default. The kernel requires AEGIS-128L and handles one IPv4 UDP packet per record on a restricted local link. The [standalone worker](vpn/README.md) prefers AEGIS-128L on eligible hardware and can group up to four packets. The managed gateway still runs in userspace. |
| **FortisWire measurements** | [ARM64 comparison](papers/matrix/README.md#native-arm64-three-way-comparison) · [Node OS driver](https://github.com/FortisNet/node-os/tree/experiment/fortiswire-kernel/image/kernel/fortiswire). Mixed bursts reached **3.018 Gbit/s** in kernel FortisWire, **2.497** in userspace and **1.624** in Linux WireGuard. The kernel prototype used more guest memory. On ARM64 loopback, kernel FortisWire delivered **39.5% higher throughput** for 1,400-byte bursts and **44.9% lower median latency** for 64-byte round trips than standalone FortisWire. All three ran on loopback in hardware-virtualised Linux on an M3 Max. |
| **FortisWire lab** | [FortisNet VPN client](https://github.com/FortisNet/vpn) · [Research paper (PDF)](papers/FortisWire.pdf) · [Reproduction guide](papers/README.md) · [Agent guide](docs/FortisWire-agent-guide.md) · [Protocol and kernel integration](docs/FortisWire.md) · [AEGIS-128L vs kernel WireGuard](docs/benchmarks/aegis-memory/README.md) · [Cipher tests](docs/benchmarks/recheck/ciphers.md) |
| **Work on the code** | [Architecture](docs/architecture.md) · [Verification](docs/verification.md) · [Contributing](CONTRIBUTING.md) |

[Browse all documentation](docs/README.md) · [Report a vulnerability](SECURITY.md)

## Release and deployment status

This repository publishes the signed node artifact with its source commit and
digest. The [release guide](docs/releasing-node.md) covers building,
signing, and publishing releases. Check the running host's `/node.json` for
the selected release and `/api/v1` for its enabled services. An enabled
service can still be missing provider configuration or data.

## License

[Apache License 2.0](LICENSE). Third-party code and its licenses are listed
in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

[FortisNet](https://fortisnet.io) · [Blockchain](https://blockchain.fortisnet.io/) ·
[XFN](https://token.fortisnet.io) · [Wallet](https://wallet.fortisnet.io)
