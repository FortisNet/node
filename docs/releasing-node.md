# Release FortisNet Node

Push an annotated Git tag such as `0.0.2` in `FortisNet/node`. GitHub
Actions uses the tag as both the GitHub release name and the version
it writes into each release manifest. A manifest
is a small text file that describes the program and includes its
SHA-256 fingerprint. Node OS uses this fingerprint to check that the
program it received matches the program described by the signed
manifest.

| Name | What it identifies |
| --- | --- |
| `0.0.2` | The Git tag, the GitHub release tag and the program version written in the manifest |
| Source commit | The exact Git revision the program was built from |
| Executable SHA-256 | The fingerprint of the compiled file for one CPU architecture |
| `node-channel-stable` | The GitHub release that holds the signed lists Node OS reads for automatic updates |

The version label is independent of the Node OS version and the
`/api/v1` API version. A later node release can be called `0.0.3` while
still serving `/api/v1`. If a release needs a correction, build a new
version so two different programs never carry the same release name.

## Where releases belong

| Publish to | What belongs here | Example |
| --- | --- | --- |
| [FortisNet/node Releases](https://github.com/FortisNet/node/releases) | Standalone `fortis-node` programs, manifests and signatures for both architectures, plus provenance for Actions tag builds. This includes unsigned drafts awaiting review and signed commit builds. | `0.0.2` or `commit-<full SHA>` |
| [FortisNet/node Releases](https://github.com/FortisNet/node/releases) | Signed update indexes, their signatures and a provenance bundle for both indexes. | `node-channel-stable`, `node-channel-edge` |
| [FortisNet/node-os Releases](https://github.com/FortisNet/node-os/releases) | Node OS disk and Docker image archives, orchestrator packages, and their verification files. | OS tags `edge` or `v0.1.0` |

Use `--repo FortisNet/node` for GitHub CLI commands that create or edit
node releases, upload node assets, or start a node signing workflow.
The Node OS maintainer can point an image pin at a verified download in
`FortisNet/node` and let the image build bundle it.

Check the destination after publishing. The published release should
report `isDraft: false` and list a binary, manifest and manifest signature
for each architecture. An Actions tag build also adds one
`fortis-node-<architecture>.intoto.jsonl` bundle per executable.

```sh
gh release view 0.0.2 --repo FortisNet/node --json tagName,isDraft,assets
```

Follow the [Node OS release audit](https://github.com/FortisNet/node-os/blob/main/docs/releasing.md#release-ownership)
to check the other repository for misplaced uploads.

## Before the first release

### The public key in `release/`

The node repository's [`release/` directory](../release/) contains
[`release/release-public.pem`](../release/release-public.pem), the public
half of the ECDSA P-256 release key. It is safe to commit and distribute.
Both signing workflows compare the public half of the key supplied by
GitHub with this file before signing. The channel workflow also uses this
file to verify release manifests and existing channel indexes.

Node OS carries the same public key in `image/release-public.pem`. Image
builds use it to verify the pinned release, and running hosts use their
installed copy to verify downloaded manifests and channel indexes.
The release key authorizes software updates. Changing the public key in
Git alone does not change what existing hosts trust. Treat a lost or
compromised private key as a coordinated key rotation.
[Node OS release key recovery](https://github.com/FortisNet/node-os/blob/main/docs/release-signing.md)

### Set up GitHub signing

1. In [FortisNet/node → Settings → Environments](https://github.com/FortisNet/node/settings/environments),
   open or create `release-signing`.
2. Under **Required reviewers**, select the maintainers who are allowed to
   approve signing. Under **Deployment branches and tags**, use a branch
   rule for `main`. The numbered tag starts the build and draft upload.
   The separate signing workflows run from `main` and use this environment.
3. On the trusted machine that holds the offline private key, compare
   these fingerprints from the root of the node checkout. The two
   commands must succeed and print the same digest.

   ```sh
   release_key_file="/path/to/offline-release-private.pem"
   openssl pkey -in "$release_key_file" -pubout -outform DER | shasum -a 256
   openssl pkey -pubin -in release/release-public.pem -outform DER | shasum -a 256
   ```

4. In that environment's **Environment secrets**, add `RELEASE_SIGNING_KEY`
   with the complete private PEM, including the header and footer. The
   runner needs a PEM it can read without a passphrase. If the offline
   PEM is encrypted, a maintainer authenticated with GitHub CLI can
   stream it directly using Bash or Zsh.

   ```sh
   (
     set -o pipefail
     openssl pkey -in "$release_key_file" |
       gh secret set RELEASE_SIGNING_KEY --repo FortisNet/node --env release-signing
   )
   gh secret list --repo FortisNet/node --env release-signing
   ```

The list shows the name of the secret. Keep the private key out of Git,
chat, build artifacts and Node OS images. Keep its offline backup
available for recovery. GitHub grants the signing job access to the
environment secret after the required review.
[GitHub environment protection](https://docs.github.com/en/actions/how-tos/deploy/configure-and-manage-deployments/manage-environments)

## 1. Push an annotated version tag

Use a bare `MAJOR.MINOR.PATCH` tag, such as `0.0.2`. Start in a clean
checkout of `FortisNet/node`. The `main` branch is protected. Merge the
release code and any workflow changes through a reviewed pull request
before tagging. Then run:

```sh
git status --short
git fetch origin main --tags
git tag -a 0.0.2 origin/main -m "FortisNet Node 0.0.2"
git push origin refs/tags/0.0.2
```

The annotated tag records which source commit you selected, who tagged
it, and the tag message. Push only the tag you intend to publish. Protect
numbered tags in GitHub so only release maintainers can create them and
existing tags cannot be moved or deleted.
[GitHub rulesets](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/managing-rulesets/creating-rulesets-for-a-repository)

Open **Actions → Build tagged node release**. GitHub Actions checks that
the tagged source is on `main`. Then it runs `make lean-verify` and builds
two hardened static Linux executables in Docker, one for Intel/AMD
(`x86_64`) and one for ARM64 (`aarch64`). Both builds must succeed before
the workflow uploads the binaries, manifests and Sigstore provenance
bundles to draft release `0.0.2` in `FortisNet/node`. The build jobs can
read repository contents and write GitHub attestations. The release key
is available only in the separately approved signing job.

To practise building without publishing, run `make lean-verify` then
`make native-release VERSION=0.0.2` from a clean checkout with Docker
running. It writes `dist/native-releases/0.0.2/<architecture>/fortis-node`
and `manifest`, plus build evidence and notices. For a manual submission,
run `./scripts/submit-node-release.sh dist/native-releases/0.0.2` with the
GitHub CLI authenticated. The numbered Git tag must already point to the
commit recorded in both manifests.

## 2. Review and sign the draft

The tag workflow starts **Sign node release** on `main`. Its first job
checks that both manifests name the tagged commit and that each executable
matches its expected architecture, size and SHA-256 fingerprint. When
the draft contains build provenance, it also verifies both executables
against the tagged build workflow, source tag and commit. The
reviewer checks the job summary for the source commit, both architectures,
binary sizes and hashes, and manifest hashes. The protected job downloads
the manifests again and checks their hashes against the summary before it
uses the key. It signs the exact bytes of each manifest with ECDSA and
SHA-256, verifies each signature against the public key, uploads the two
signature files, and publishes the draft.

If the draft exists but automatic dispatch failed, start signing directly
from `main`.

```sh
gh workflow run sign-node-release.yml --repo FortisNet/node --ref main -f version=0.0.2
```

### Verify a published download

Each CPU architecture has a binary, a manifest and a signature. This
example checks x86-64. Use `aarch64` for ARM64.

```sh
verification_dir=$(mktemp -d)
asset=fortis-node-x86_64
gh release download 0.0.2 --repo FortisNet/node --dir "$verification_dir" \
  --pattern "$asset" --pattern "$asset.manifest" --pattern "$asset.manifest.sig"
openssl dgst -sha256 -verify release/release-public.pem \
  -signature "$verification_dir/$asset.manifest.sig" "$verification_dir/$asset.manifest"
shasum -a 256 "$verification_dir/$asset"
grep '^sha256=' "$verification_dir/$asset.manifest"
```

The signature check should print `Verified OK`. Then compare the two
SHA-256 values. The signature authenticates the manifest, and the
manifest's hash identifies the exact executable. The manifest also records
the source commit, architecture, size, storage epoch and host interface.

For an Actions tag build, verify the executable's provenance separately
using the source commit recorded in the verified manifest.

```sh
gh release download 0.0.2 --repo FortisNet/node --dir "$verification_dir" \
  --pattern "$asset.intoto.jsonl"
source_commit=$(sed -n 's/^source_commit=//p' "$verification_dir/$asset.manifest")
gh attestation verify "$verification_dir/$asset" --repo FortisNet/node \
  --bundle "$verification_dir/$asset.intoto.jsonl" --deny-self-hosted-runners \
  --signer-workflow FortisNet/node/.github/workflows/build-tagged-release.yml \
  --source-ref refs/tags/0.0.2 --source-digest "$source_commit"
```

### Pin the release in a Node OS image

The current build defaults to host interface 2. This tells Node OS that the
node expects a private readiness check before it can take over public
HTTPS. Check the target host's supported range in `/node.json` before
planning a rollout. [Update handover](node-updates.md#update-handover)

To bundle this version into future Node OS images, a maintainer runs
`./tools/pin-node-release.sh 0.0.2` from the separate `node-os` checkout
and opens a pull request for the generated image pin.
[Node OS image pinning](https://github.com/FortisNet/node-os/blob/main/docs/releasing.md#putting-a-node-release-into-the-images)

## 3. Promote the release to the stable channel

The binary release holds the program, signed manifests and their
signatures. The channel indexes tell Node OS which versions it can
download. Publishing the channel is a separate step. Deploy Node OS with support for
the exact-version release URLs before promoting a bare-tag release. Older
updaters look for a different URL. New updaters require the exact tag in
the signed version field and cannot fetch old numbered releases published
under a prefixed tag. An existing image pin carries its own download URL.

1. In **Actions** on `FortisNet/node`, open **Publish signed node channel**.
   Choose version `0.0.2` and channel `stable`. With GitHub CLI you can run:

   ```sh
   gh workflow run publish-node-channel.yml --repo FortisNet/node --ref main \
     -f version=0.0.2 -f channel=stable
   ```

2. The workflow verifies the programs and their signed manifests. It reads
   the existing signed indexes and prepares an authoritative format 3 index
   and a legacy format 2 index for each architecture. Both get higher
   sequences. The workflow attests all four files before they reach the
   protected `release-signing` job.
3. The signing job publishes the `index-v3-ARCH` and `index-ARCH` assets with
   their signatures and the provenance bundle. Only releases without version
   bounds appear in the legacy index. Both indexes expire after 30 days.
   Run the workflow again before expiry, even when the channel still points
   to the same release.

Commit any version requirement in
[`config/node-os-compatibility`](../config/node-os-compatibility) before
tagging. Roll out a Node OS build with format 3 support before promoting a
bounded release. Older hosts continue to see the last compatible legacy
release. For an initial rollout, test the bounds on `edge` before promoting
the release to `stable`.

Pinning controls what a newly built image bundles. Channel publication
controls what already deployed hosts can discover.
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
updater is doing. Compare `running.version` with `0.0.2`. Use
`running.sha256` to check the exact executable. To practise the build and
installation with a local key and without publishing anything, follow the
[manual Docker test](manual-docker-test.md).


## 5. Retire old releases

Before deleting a public release, check which Node OS image pins (including
open pull requests and historical tags you still intend to rebuild) and
signed channel indexes refer to it. Move the pins to a verified replacement,
test the image build, and publish updated signed indexes if the retired
version is still advertised. Hosts that already have an installed binary
or an image with the binary bundled can continue running it. Fresh
downloads and image rebuilds that still point to the removed release will
fail.

Delete the GitHub release with `gh release delete TAG --repo FortisNet/node`.
This removes its downloadable assets and preserves the Git source tag.
A correction to a published binary should get a new version. Node OS can
roll back to a locally retained, previously verified executable when a
candidate fails. [Node OS release cleanup](https://github.com/FortisNet/node-os/blob/main/docs/release-signing.md#7-deleting-old-node-releases-safely)

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Pushing a tag starts no build | The tagged commit on `main` must contain the tag workflow. Use a bare tag such as `0.0.2` and check the Actions tab in `FortisNet/node`. |
| A signing job is waiting | Open the run summary, verify its contents, then use **Review deployments** as a configured reviewer. |
| The job reports a missing or mismatched key | Confirm the environment secret exists and compare its source PEM's public fingerprint with `release/release-public.pem`. |
| A published release is missing from automatic updates | Check the host's channel and auto-update settings, the signed index expiry, the required host interface and the host's exact-version URL support. |
| The Node OS image build returns HTTP 404 | Check `image/node-release.conf`. If its release was removed, create a new pin from a published, signed release and update branches that still use the removed pin. |
