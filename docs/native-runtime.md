# Native release build and runtime contract

This document describes how to build and sign a release of the node, what a release contains, and what the released program needs from the machine that runs it. Release engineers and anyone who runs the node outside a development checkout need it.

A release is one static Linux executable for x86-64 or ARM64, with a manifest and a signature. It contains no shell, interpreter, compiler or updater. Installing a release on a host, switching between releases, backing up the database and restarting the node are the job of the host. [FortisNet Node OS](https://github.com/FortisNet/node-os) is the reference host: its orchestrator verifies signed releases, updates and recovers the node, obtains the HTTPS certificate and runs the node unprivileged in its own container. See its [release documentation](https://github.com/FortisNet/node-os/blob/main/docs/releases.md).

## Build

Requirements: Docker, Python 3, and a complete passing `make verify` or `make lean-verify` report for the current checkout. The build refuses to start when a verified input has changed since the report was written ([verification.md](verification.md)).

```sh
make native-release VERSION=1.0.0
```

This runs [scripts/build-native-release.sh](../scripts/build-native-release.sh) once for each architecture and writes:

```text
dist/native-releases/1.0.0/x86_64/
dist/native-releases/1.0.0/aarch64/
  fortis-node               stripped executable, mode 555
  fortis-node.debug         the same program with symbols
  manifest                  what the signature covers
  hardening.json            compiler flag and ELF checks
  hardening-probes.json     results of run-time hardening probes
  compiler-commands.jsonl   every compiler invocation
  stack-usage/              stack frame reports
  licenses/                 notices for this project and its static dependencies
```

A version is 1 to 64 characters from `a-z A-Z 0-9 . _ -`. The build refuses to overwrite an existing release.

Use `commit-SHA` as the version when an operator will select the build by
Git commit. Build from a clean checkout of a commit reachable from
`FortisNet/node`'s `main`, then submit both architecture bundles to the
signing workflow. The signed `source_commit` must match the full SHA.
The workflow and the operator command are documented in
[Node OS commit releases](https://github.com/FortisNet/node-os/blob/main/docs/releases.md#install-a-build-by-git-commit).

The build runs in a container made from [Dockerfile.native-build](../Dockerfile.native-build) with a pinned Alpine image, musl 1.2.6 and GCC 15.2.0. It copies the sources into a separate volume, so release objects never mix with development objects. It compiles with `-Os`, C++23, link-time optimization and dead-section removal, and links statically.

Before it writes a release, the build:

- runs the spot provider owner integration test against the release objects, with a generated CA and local fixtures. This exercises the deepest stack use in the program with the release compiler flags, which a health check alone would not;
- fails if the executable has an ELF interpreter or a shared-library dependency;
- checks stack frames ([resource-budgets.md](resource-budgets.md#stack-qualification));
- checks hardening, as described next.

### Hardening checks

The required flags are in [scripts/native_hardening.mk](../scripts/native_hardening.mk): position-independent code, strong stack protector, stack-clash protection, `_FORTIFY_SOURCE=3`, libstdc++ assertions, a static PIE link, read-only relocations, immediate binding, a non-executable stack and separate code segments.

[scripts/compiler_audit.py](../scripts/compiler_audit.py) records every compiler command. [scripts/native_hardening.py](../scripts/native_hardening.py) then checks that each source file was compiled with the required flags and that the stripped ELF has the expected properties. It writes `hardening.json`. `tests/native_hardening_probe.py` writes `hardening-probes.json`.

These checks cover code compiled by this build. The prebuilt C and C++ runtime libraries and handwritten assembly are outside compiler instrumentation.

### The manifest

`manifest` is a short text file of `key=value` lines:

| Key | Meaning |
| --- | --- |
| `format` | `2` for interface-only releases, or `3` for releases that set Node OS version bounds |
| `version` | The version given to the build |
| `architecture` | `x86_64` or `aarch64` |
| `runtime` | `linux-musl-static-v1` |
| `storage_epoch` | The on-disk storage format the release reads and writes. Currently `1` |
| `min_node_os_version` | Required in format 3. The oldest supported Node OS version, inclusive |
| `max_node_os_version` | Optional in format 3. The newest supported Node OS version, inclusive |
| `sha256`, `bytes` | Hash and size of `fortis-node` |
| `source_commit` | The Git commit, or `unknown` when the checkout had uncommitted changes to verified inputs |
| `build_inputs_sha256` | Digest of the verified input hashes |

Two releases with the same `storage_epoch` can open each other's stores. A release that changes the storage format must change the epoch, and a host must not switch between epochs without a migration procedure.

To pin the host version for a release, commit the bounds in
[`config/node-os-compatibility`](../config/node-os-compatibility) with the
change that requires them. For example:

```ini
min_node_os_version=1.2.3
max_node_os_version=1.5.0
```

Use numeric `MAJOR.MINOR.PATCH` values without a `v` prefix. Omit the
maximum to allow newer versions that meet the host interface requirement.
The build applies the same policy to both architectures automatically. The
signing workflow checks that the manifest bounds match the tagged source.
Leave the file unset for releases whose host interface fully describes
compatibility.

## Sign and verify

Official releases are signed by the protected GitHub Actions workflow in
`FortisNet/node`. The node repository's
[`release/release-public.pem`](../release/release-public.pem) is the
public verification key. The signing job checks the private key supplied
by the `RELEASE_SIGNING_KEY` environment secret against that file.
[Release workflow and key setup](releasing-node.md#before-the-first-release)

For a local build, use a disposable test key and a test Node OS instance
configured to trust it. [Manual Docker test](manual-docker-test.md)

Each `manifest.sig` is an ECDSA signature over the exact bytes of its
manifest. A host verifies the signature with its trusted public key,
then verifies the size and SHA-256 hash of the executable against the
signed manifest.

Keep `fortis-node.debug` and the reports with the release, privately. Do not install the debug file on a node.

## What the program needs at run time

The node is one process. It needs no root privileges, no Linux capabilities and no writable files outside its data directory.

| Need | Detail |
| --- | --- |
| Data directory | `FORTIS_KV_DIR`: a writable directory on durable storage. The node takes an exclusive lock on it. Never start two nodes on one directory |
| Port | One argument, `fortis-node [port]`, or `PORT`. Default 8788. Alternatively `FORTIS_LISTEN_FDS=PORT=FD,...` names listeners that the host has already opened; the node then binds nothing |
| Health | `FORTIS_HEALTH_PORT`: optional separate port that serves only `/healthz`. Publish it on loopback only |
| CA bundle | `FORTIS_CA_BUNDLE_PATH`: PEM file used to verify providers. The executable can use the system bundle when this is unset. Restart the node after replacing the file |
| Service controls | All eight services default to on. Use the startup settings or `--disable-service ID` before the port. See [service IDs and routes](node-home.md#service-list) |
| HTTPS | `FORTIS_HTTPS_CERT_DIR` and related variables ([native-https.md](native-https.md#configuration)) |
| Capacity | `FORTIS_HTTPS_MAX_CONNECTIONS`, `FORTIS_HTTPS_MAX_CONNECTIONS_PER_ADDRESS`, `FORTIS_HTTPS_KEEP_ALIVE_IDLE_SECONDS` and `FORTIS_HTTP_MAX_WORKERS`: optional limits for a host that serves many clients at once, with the memory each connection costs ([native-https.md](native-https.md#connection-and-worker-ceilings)) |
| Secrets | Provider keys as environment variables or as private key files, for example `FORTIS_COINGECKO_API_KEY_FILE` and `ANTHROPIC_API_KEY_PATH`. Never build them into an image |
| Release and health reports | `FORTIS_RELEASE_STATUS_DIR` (default `/deployment`): optional read-only directory written by the host ([node-updates.md](node-updates.md)) |
| Mode | `NODE_ENV` and `ATTESTATION_MODE` select development or production policy |
| Logging | The node writes log lines to standard error. `FORTIS_LOG_LEVEL` is `error`, `warn`, `info` (default) or `debug` |
| Operating system | Entropy, a monotonic and a wall clock, DNS and outbound TCP |

[src/config/native_config.h](../src/config/native_config.h) documents every variable. An invalid value stops startup with exit code 2 and a message that names the variable. Secrets are never printed.

Signals:

| Signal | Effect |
| --- | --- |
| `SIGTERM`, `SIGINT` | Stop accepting, finish and join all work, close the store, exit. Durably acknowledged asynchronous jobs resume after the next start |
| `SIGHUP` | Reload HTTPS certificates |

The node handles `SIGTERM` correctly as process 1 of a container.

A suitable container for the node has a read-only root filesystem, a non-root user, all capabilities dropped, memory and process limits, the data directory mounted read-write, and the certificate and report directories mounted read-only. The node does not restart itself after a crash, so the host must supervise it.

## Storage and updates

Release manifests request host interface 2 by default. This gives the host
a private readiness check before public activation. For a host that offers
interface 1, build with
`FORTIS_RELEASE_HOST_INTERFACE=1 make native-release VERSION=1.2.3`.
[Update handover](node-updates.md#update-handover)

- The store survives a process kill: startup replays the log and discards an incomplete last frame ([kv-capacity.md](kv-capacity.md)).
- Back up the whole data directory while the node is stopped, including a `fortis.kv.recover` file if one exists. [scripts/kv_backup.py](../scripts/kv_backup.py) validates and copies a store.
- When a new release fails, go back to the previous executable and keep the current data. Do not restore an older backup over writes that the newer release has acknowledged.
- One process owns the store. An update therefore includes a short interruption. Multiple writers and replication are not supported.

## Tests

`make verify` includes tests of the release and hardening scripts (`tests/native_release_test.py`, `tests/native_hardening_test.py`, `tests/stack_budget_tool_test.py`) and runs ShellCheck on the release shell scripts. The tests that install a release on a host, update it and recover from failures are in [FortisNet Node OS](https://github.com/FortisNet/node-os).

## Optional WireGuard enrollment

On a Linux Node OS HTTPS host, the orchestrator provides
`FORTIS_WIREGUARD_SOCKET=/run/fortis-wireguard/control.sock` and mounts its
directory read-only into the serving worker. The host opens the socket when
the operator enables the service. Standalone builds and release preflight
do not receive the socket.

`POST /api/v1/wireguard/peers` takes JSON containing only a client's
WireGuard `publicKey`. The route checks the normal device bearer token and
request quota, and uses the authenticated device ID in the host request.
A client generates its private key locally. Node OS matches the public key and
device ID against an operator approval or delegates the decision to the node
application, then returns a limited, expiring lease.
The HTTPS response uses `Cache-Control: no-store`. Retrying the same
enrollment returns the same lease and expiry.

The worker needs no Linux network capability to enroll. Node OS owns socket
authorization, persistent lease state, peer removal and packet limits.
`GET /api/v1/wireguard/peers/me` reads the authenticated device’s lease,
kernel counters and five-minute history. `DELETE` on the same path removes
that device’s lease in delegated mode. The public `/wireguard` dashboard
contains host aggregates.

The node application owns device eligibility and presentation of the peer
lifecycle. Read the current lease before offering to connect. To replace the
key or start a fresh lease in delegated mode, remove the old lease and submit
the requested public key again. Apply the returned endpoint, address, server
key, and allowed IPs before reconnecting. Repeating enrollment with the same
key recovers the existing lease without extending its expiry. With operator
approval required, the host administrator revokes the old lease and approves
the replacement key.

Node OS sets the delegation flag and retains operator controls. A host block
prevents a device from re-enrolling. In the application, distinguish a missing
or expired lease, an operator refusal, and an unavailable helper. At most two requests wait for the helper at the same time, each up to
750 ms, and further requests get `503 WIREGUARD_UNAVAILABLE` at once. After a
request times out, the node answers `503` at once for two seconds and then
lets one request try the helper again. Only that request can end the pause,
so a stalled helper holds at most two HTTP workers at first and one afterwards.
An enrollment that timed out may still have been applied. Repeat it with the
same key to read the lease.

To keep a lease past its deadline in delegated mode, send the enrollment
with `"renew": true` and the key of the current lease. The peer keeps its
address and its WireGuard session, and the reply carries the new
`expiresAtMs`. While more than half of the lease time is left, the reply is
the unchanged lease, so a client can ask on every start. A renewal for a
device without a lease returns `404`, and one the host refuses returns `403`.

In delegated mode the host can make a device wait between two fresh leases.
The enrollment then returns `429 WIREGUARD_ENROLL_COOLDOWN` with `Retry-After`.
Repeating an enrollment for a lease the device already holds is never delayed.
When a device is revoked through `POST /v1/devices/revoke`, the node asks the
host to end that device's lease in either mode. This is best effort. The
lease also ends at its own deadline.

`/wireguard.json` holds the current counters and the current five-minute
bucket. `/wireguard-history.json` holds the closed buckets and changes once
per bucket.
[WireGuard host setup and limits](https://github.com/FortisNet/node-os/blob/main/docs/wireguard.md)
