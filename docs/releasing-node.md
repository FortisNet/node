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

With the `node` and `node-os` checkouts next to one another, run these
commands from `node-os`. The GitHub CLI needs permission to create a
draft release and start the signing workflow.

```sh
gh auth status
./tools/submit-node-release.sh ../node/dist/native-releases/0.0.1
```

The script uploads the two programs and manifests to a draft named
`node-0.0.1` in `FortisNet/node-os`. It starts the **Sign node release**
workflow. In GitHub Actions, a release reviewer checks the version,
architectures, sizes and fingerprints, then approves the protected
signing job. That job signs each manifest and publishes the binaries,
manifests and signatures. The build and upload commands do not require
access to the private signing key.

The workflow also proposes a pull request to bundle `0.0.1` into future
Node OS images. Merging that pull request changes the copy that comes
with a newly built image. Existing hosts discover releases through the
signed channel list in the next step.
[Signing and image pinning](https://github.com/FortisNet/node-os/blob/main/docs/releasing.md#the-node-release-inside-the-images)

## 3. Put 0.0.1 in the stable channel

The **Sign node release** workflow publishes `node-0.0.1` and proposes
the image pin. Channel publication is a separate job an authorized
release maintainer performs with the release signing key.

1. Download both architectures' published files from `node-0.0.1`.
   For each architecture, put the three files in its own folder
   using the local names `fortis-node`, `manifest` and `manifest.sig`.
   Check the manifest signature against Node OS's
   `image/release-public.pem` before using it.
2. On the trusted signing machine, start from a local copy of the latest
   published stable indexes and signatures, if the channel already
   exists. Put those files in `$STORE_FOLDER/node-channel-stable/`
   under their original names and verify the signatures. Start with an
   empty store folder for the first publication only. If an existing
   channel cannot be downloaded or verified, resolve that before
   signing a replacement.
3. From the `node-os` checkout, add the release for each architecture.
   In this example `SIGNED_RELEASE` points to the folder from step 1,
   `STORE_FOLDER` names the working copy of the store, and `SIGNING_KEY`
   points to the private key file on the trusted machine.

   ```sh
   for arch in x86_64 aarch64; do
     openssl dgst -sha256 -verify image/release-public.pem \
       -signature "$SIGNED_RELEASE/$arch/manifest.sig" "$SIGNED_RELEASE/$arch/manifest" || exit 1
     python3 tools/publish_release.py --layout flat --channel stable \
       "$STORE_FOLDER" "$SIGNED_RELEASE/$arch" "$SIGNING_KEY" || exit 1
   done
   ```

   The publisher checks the binary fingerprint, increments the index
   sequence for that architecture, and signs the new index. Check that
   both indexes list `0.0.1` and that their signatures verify.

   ```sh
   for arch in x86_64 aarch64; do
     index="$STORE_FOLDER/node-channel-stable/index-$arch"
     openssl dgst -sha256 -verify image/release-public.pem \
       -signature "$index.sig" "$index" || exit 1
   done
   ```

4. Publish `index-x86_64`, `index-x86_64.sig`, `index-aarch64` and
   `index-aarch64.sig` as assets of the GitHub release tagged
   `node-channel-stable` in `FortisNet/node-os`. For the first
   publication, create it as a draft, upload all four assets, then publish
   it. For later releases, update those four assets of the same channel.
   Leave the versioned releases available and unchanged. The channel
   index expires, so refresh it before the expiry even when the release
   stays the same.
   [Channel layout, sequence and expiry](https://github.com/FortisNet/node-os/blob/main/docs/releases.md#the-release-list)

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
