# Release FortisNet Node 0.0.1

Use `VERSION=0.0.1` when you build a release in the `node` repository.
The build writes `version=0.0.1` into each release manifest. A manifest
is a small text file that describes the program and includes its
SHA-256 fingerprint. Node OS uses this fingerprint to check that the
program it received matches the program described by the signed
manifest.

| Name | What it identifies |
| --- | --- |
| `0.0.1` | The name you give this release of the node program |
| Source commit | The exact Git revision the program was built from |
| Executable SHA-256 | The fingerprint of the compiled file for one CPU architecture |
| `node-0.0.1` | The GitHub release that holds the node's downloadable files |
| `node-channel-stable` | The GitHub release that holds the signed lists Node OS reads for automatic updates |

The version label is independent of the Node OS version and the
`/api/v1` API version. A later node release can be called `0.0.2` while
still serving `/api/v1`. If a release needs a correction, build a new
version so two different programs never carry the same release name.

## 1. Check the source and build

Run these commands from the root of the `node` checkout. You need Git,
Make, Python 3, and a running Docker engine. Build from a clean, committed
checkout so the manifest can record its full source commit.

```sh
git status --short
git rev-parse HEAD
make verify
make native-release VERSION=0.0.1
```

Wait for verification to pass before packaging. The release builder
checks that the current source files still match the verification report.
For a local practice build, the build-and-lint gate `make lean-verify`
can also qualify the packaging command. [Verification guide](verification.md)

By default, the command builds one Linux executable for each supported
CPU architecture. `x86_64` is for Intel or AMD hosts and `aarch64` is
for ARM64 hosts. Docker runs the build tools. The output is the node
program that Node OS will launch.

```text
dist/native-releases/0.0.1/
  x86_64/
    fortis-node
    manifest
  aarch64/
    fortis-node
    manifest
```

The folders also contain build evidence and notices. There is no release
signature yet. To see the version, architecture, fingerprint, source
commit and required host interface, run the following.

```sh
for arch in x86_64 aarch64; do
  grep -E '^(version|architecture|sha256|source_commit|host_interface)=' \
    "dist/native-releases/0.0.1/$arch/manifest"
done
```

The current build defaults to host interface 2. This tells Node OS that the
node expects a private readiness check before it can take over public
HTTPS. Check the target host's supported range in `/node.json` before
planning a rollout. [Update handover](node-updates.md#update-handover)

## 2. Submit the files for signing

From the root of the `node` checkout, run the following. The GitHub CLI
needs permission to create a draft release and start the signing workflow.

```sh
gh auth status
./scripts/submit-node-release.sh dist/native-releases/0.0.1
```

The script uploads the two programs and manifests to a draft named
`node-0.0.1` in `FortisNet/node`. It starts the **Sign node release**
workflow. In GitHub Actions, a release reviewer checks the version,
architectures, sizes and fingerprints, then approves the protected
signing job. That job signs each manifest and publishes the binaries,
manifests and signatures. The build and upload commands do not require
access to the private signing key.

To bundle this version into future Node OS images, a maintainer runs
`./tools/pin-node-release.sh 0.0.1` from the separate `node-os` checkout
and opens a pull request for the generated image pin.
[Node OS image pinning](https://github.com/FortisNet/node-os/blob/main/docs/releasing.md#putting-a-node-release-into-the-images)

## 3. Put 0.0.1 in the stable channel

The binary release holds the program, signed manifests and their
signatures. The channel indexes tell Node OS which versions it can
download. Publishing the channel is a separate step.

1. In **Actions** on `FortisNet/node`, open **Publish signed node channel**.
   Choose version `0.0.1` and channel `stable`. With GitHub CLI you can run:

   ```sh
   gh workflow run publish-node-channel.yml --repo FortisNet/node --ref main \
     -f version=0.0.1 -f channel=stable
   ```

2. The workflow verifies the published programs and their manifests
   against the release key. It reads any existing signed indexes and
   prepares a new index for each architecture with a higher sequence.
   A reviewer checks the job summary and approves the protected
   `release-signing` job.
3. The signing job publishes `index-x86_64`, `index-x86_64.sig`,
   `index-aarch64`, and `index-aarch64.sig` on the
   `node-channel-stable` release in `FortisNet/node`. The indexes expire
   after 30 days. Run the workflow again before they expire, even if
   the channel still points to the same release.

Both signing workflows use the `RELEASE_SIGNING_KEY` secret in the
`release-signing` environment in `FortisNet/node`. The maintainer
provisions it from the offline copy of the existing release key.
Its public half must match this repository's
`release/release-public.pem` and Node OS's trusted public key.
[Channel format](https://github.com/FortisNet/node-os/blob/main/docs/releases.md#the-release-list)

## 4. See what Node OS does

At startup, a host with automatic updates enabled requests the stable
index for its own architecture. It verifies the list's signature,
validity period and sequence number, then picks the newest compatible
entry in the publisher's order. The order comes from the index, so
setting a Git tag or giving a version a larger number alone will not
change what the host picks.

The host downloads the files, checks the manifest and executable, and
runs readiness checks before making the new node public. An already
running host checks periodically and can wait a short random interval
before installing. When the index is absent, the landing page says
**No signed node release is available on this channel yet.** A new host
uses the signed copy bundled in its image when available. A running host
keeps serving the release it already has.

On a Node OS machine, use these commands to check the channel and the
installed version. In Docker, prefix `fortis` commands with
`docker exec CONTAINER` instead of `doas`.

```sh
doas fortis releases
doas fortis auto-update status
doas fortis status
```

The landing page and `/node.json` show which release runs and what the
updater is doing. Compare `running.version` with `0.0.1`. Use
`running.sha256` to check the exact executable. To practise the build and
installation with a local key and without publishing anything, follow the
[manual Docker test](manual-docker-test.md).
