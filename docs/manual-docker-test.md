# Manually test Node OS and the node with Docker

Start Node OS on your computer with no node installed. Then build the node
from source, sign its release with a local test key and tell Node OS to
install it. The test passes when the same Node OS container serves the
release you built over HTTPS.

## Choose the test for your change

- To check a page or API explorer change quickly, use `make dev-check AREA=preview`.
  It starts only a fresh development node in Docker and prints its loopback URL.
  For a full Node OS lab with one command per operation, use the
  [quick Docker lab](https://github.com/FortisNet/node-os/blob/main/docs/manual-node-debug-test.md#quick-docker-lab).
- To test the **signed update workflow**, follow the numbered steps on this page.
  They create a local signing key and exercise signature verification as part of installation.
- To try **your own code in Docker** without a test signing key, use `fortis update --unsigned`
  on a Node OS lab with its administrator opt-in enabled. The Node OS guide walks through
  building the Linux executable and manifest, copying them with `docker cp` or `scp`, logging in
  with SSH, and checking that HTTPS serves the expected version and fingerprint. In a checkout,
  open `node-os/docs/manual-node-debug-test.md` from the parent directory of the two repositories.
  [Manual node debug test](https://github.com/FortisNet/node-os/blob/main/docs/manual-node-debug-test.md)

An **image** is the files Docker uses to start a **container**, which is a
running instance of that image. In this test, Docker runs Node OS. Inside it,
the **orchestrator** is the program that verifies the release and uses
`crun` to start the node in its own sandbox. A second Docker container runs
the repository's test certificate authority, which issues an HTTPS
certificate for `127.0.0.1` (your own computer).

## 1. Prepare your computer

You need a running Docker Desktop or a local Docker Engine, plus Git,
Make, Python 3, curl and OpenSSL on your computer. The first build downloads
images and dependencies and can take several minutes. Put the two
repositories next to each other, in folders named `node` and `node-os`.
Open a terminal in their parent folder. Use that same terminal for the
steps below so it remembers the variables you set.

```sh
ls node/README.md node-os/README.md
docker version
```

The first command should list both files. The second should show both a
**Client** and a **Server** section. If the server is unavailable, start
Docker and try again. Use Docker's own CPU architecture for this test.
`arm64` (for example, Apple silicon) maps to `aarch64` in the release
folder. `amd64` (Intel or AMD) maps to `x86_64`. The nested runtime needs
native execution.

```sh
ROOT="$PWD"
LAB=$(mktemp -d "${TMPDIR:-/tmp}/fortis-local-lab.XXXXXX")
VERSION="local-docker-$(date -u +%Y%m%dT%H%M%SZ)"
case "$(docker version --format '{{.Server.Arch}}')" in
  arm64) ARCH=aarch64 ;;
  amd64) ARCH=x86_64 ;;
esac
printf 'Local files: %s\nRelease: %s (%s)\n' "$LAB" "$VERSION" "$ARCH"
```

This guide uses ports `18080` (HTTP) and `18443` (HTTPS) on your computer.
If either is already in use, choose free ports and substitute them in the
Docker port mappings and URLs below. The ports inside the containers remain
`80` and `443`. For a repeat run, use the cleanup in step 8 on your
previous lab first, or choose new names for its containers and volumes.

## 2. Build the Node OS development image and create a test signing key

```sh
(cd "$ROOT/node-os" && ./image/build-dev-image.sh fortis-node-os:manual-source-dev)
```

Wait for `Built fortis-node-os:manual-source-dev`. The development builder
compiles the orchestrator from your `node-os` checkout, then puts it and
the `fortis` command on the published Node OS image. The published image
supplies Alpine and the container runtime. Step 4 tells the orchestrator
to skip the bundled release so you can see the host before installing
your own.

The tag after the script name identifies the Docker image locally.
`docker image inspect fortis-node-os:manual-source-dev` shows its
`org.opencontainers.image.revision` label. The build also records the tag,
Node OS commit and whether the checkout had local changes in
`/etc/fortis-image` inside the container.

```sh
(umask 077; openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 \
  -out "$LAB/signing-key.pem")
openssl pkey -in "$LAB/signing-key.pem" -pubout -out "$LAB/release-public.pem"
chmod 644 "$LAB/release-public.pem"
```

The private key signs your release and stays on your computer. The public
key goes into the test container so Node OS can check the signature. Use
a fresh test key for this lab.

## 3. Start the local certificate authority

Copy the following block as one command group. It runs the same Python
fixture used by Node OS's Docker smoke test. It puts the authority's
public certificate and address in a Docker volume, a named storage area
that the two containers can share. The authority keeps its private key
inside its own container.

```sh
docker volume create fortis-manual-ca
docker volume create fortis-manual-data
docker run -d --name fortis-manual-authority \
  -p 127.0.0.1:18080:80 -p 127.0.0.1:18443:443 \
  --mount "type=volume,source=fortis-manual-ca,target=/shared" \
  --mount "type=bind,source=$ROOT/node-os/tests,target=/tests,readonly" \
  alpine@sha256:71e9b7bae160ba167fa17414401b94cbcdaf3c32feeab9298bd794a2a0614c35 sh -euc '
  apk add --no-cache python3 openssl
  export PYTHONPATH=/tests
  exec python3 -c "
from pathlib import Path
import time
from acme_fixture import Authority
from tls_ca import create_certificates

work = Path(\"/tmp/authority\")
work.mkdir()
ca, cert, key, _ = create_certificates(work, \"IP:127.0.0.1\")
authority = Authority(work / \"acme\", ca, work / \"ca.key\", cert, key, 80)
shared = Path(\"/shared\")
(shared / \"ca.pem\").write_bytes(ca.read_bytes())
(shared / \"directory\").write_text(authority.url(\"/dir\"))
time.sleep(10 ** 7)
"'
```

Run the next command until it prints an address ending in `/dir`. The
authority installs its tools on startup, so the file can take a few
seconds to appear. If it never appears, check
`docker logs fortis-manual-authority`.

```sh
docker exec fortis-manual-authority cat /shared/directory
```

## 4. Start Node OS and check that it has no node

```sh
DIRECTORY=$(docker exec fortis-manual-authority cat /shared/directory)
docker cp fortis-manual-authority:/shared/ca.pem "$LAB/ca.pem"
docker run -d --name fortis-manual-os \
  --network container:fortis-manual-authority \
  --cap-add SYS_ADMIN --cap-add NET_ADMIN --cap-add SYS_PTRACE \
  --security-opt apparmor=unconfined --cgroupns private \
  --init --stop-timeout 240 \
  --mount "type=volume,source=fortis-manual-data,target=/var/lib/fortis" \
  --mount "type=volume,source=fortis-manual-ca,target=/shared,readonly" \
  --mount "type=bind,source=$LAB/release-public.pem,target=/usr/share/fortis/release-public.pem,readonly" \
  -e FORTIS_NATIVE_BAKED_RELEASE= -e FORTIS_NATIVE_AUTO_UPDATE=0 -e FORTIS_NATIVE_RELEASE_STORE= \
  -e FORTIS_NATIVE_REQUIRE_CLOCK=0 -e FORTIS_HTTPS_IP=127.0.0.1 \
  -e FORTIS_NATIVE_ACME_LOOPBACK=1 -e "FORTIS_NATIVE_ACME_DIRECTORY=$DIRECTORY" \
  -e FORTIS_NATIVE_TLS_CA=/shared/ca.pem \
  fortis-node-os:manual-source-dev
```

The containers share a network, so the authority can check Node OS on
`127.0.0.1:80` inside Docker. Docker publishes the two ports on your
computer's loopback address through the authority container. The three
named capabilities and the private control groups give Node OS the
permissions its nested runtime needs. The environment settings select the
local authority and disable automatic installation for this test.

```sh
curl -fsS http://127.0.0.1:18080/node.json | python3 -m json.tool
curl -sS -o /dev/null -w 'HTTP %{http_code}\n' http://127.0.0.1:18080/health.json
```

If you get a connection error, wait a few seconds and try again. Look for
`"runsIn": "container"` and `"running": null` in the first command's
output. Expect `HTTP 503` from the second command because there is no
serving node yet. You can also open the [HTTP setup page](http://127.0.0.1:18080/).

Ask Node OS to obtain the HTTPS certificate. On ordinary first boot it
does this as part of installing its bundled node. Here you trigger it
explicitly because you disabled that install.
For a test of automatic first boot, leave the bundled release enabled
and run `./image/test-container.sh fortis-node-os:manual-source-dev --keep`
from `node-os/`. The smoke test starts a local certificate authority
because `127.0.0.1` is loopback and the public certificate flow needs
a public address.

```sh
docker exec -e FORTIS_NATIVE_WAIT_LOCK=1 fortis-manual-os fortis certificates
```

Expect `Certificates renewed`, or `Certificates are current` if you run
the command again. `FORTIS_NATIVE_WAIT_LOCK=1` lets the command wait if
the supervisor is doing a health check.

## 5. Build, sign and install the node from your checkout

From the parent folder, run the release builder for Docker's architecture.
The builder requires a passing verification report for the current source.
This command group reuses a matching report if one exists. Otherwise it
runs the shorter build-and-lint gate described in [verification.md](verification.md).
Wait for `Unsigned release:` before continuing. A failed build needs to be
fixed before you can install a release.

```sh
(
  cd "$ROOT/node" &&
  { python3 scripts/native_release.py --check-inputs || make lean-verify; } &&
  ./scripts/build-native-release.sh "$VERSION" "$ARCH"
)
```

The release folder contains `fortis-node` (the compiled program) and
`manifest` (its version, CPU architecture and SHA-256 fingerprint).
The `VERSION` supplied at build time is the release label. The manifest's
`source_commit` records the Git commit if the verified source inputs are
clean, or `unknown` if those inputs have local changes.
Signing creates `manifest.sig`, which lets anyone with the public key
verify who signed that exact manifest.

```sh
RELEASE="$ROOT/node/dist/native-releases/$VERSION/$ARCH"
"$ROOT/node/scripts/sign-native-release.sh" "$RELEASE" "$LAB/signing-key.pem"
openssl dgst -sha256 -verify "$LAB/release-public.pem" \
  -signature "$RELEASE/manifest.sig" "$RELEASE/manifest"
```

After you see `Verified OK`, copy the three release files into an upload
folder in the running container. Then call the same installer that Node
OS uses on first boot. It checks the signature and executable fingerprint
again, tests the candidate, prepares the data directory, starts the worker
under `crun` and observes its health before accepting it. Allow at least
30 seconds for the observation period.

```sh
docker exec fortis-manual-os mkdir -p /tmp/local-node-release
for file in fortis-node manifest manifest.sig; do
  docker cp "$RELEASE/$file" "fortis-manual-os:/tmp/local-node-release/$file"
done
docker exec -e FORTIS_NATIVE_WAIT_LOCK=1 fortis-manual-os fortis update /tmp/local-node-release
```

Expect `Verified and accepted release` followed by your version and its
SHA-256 fingerprint.

To select a build by commit, first check the `source_commit` in its
manifest. With a signed build of a main-branch commit, you can use the
same uploaded folder and pass the full SHA:

```sh
SHA=$(sed -n 's/^source_commit=//p' "$RELEASE/manifest")
docker exec -e FORTIS_NATIVE_WAIT_LOCK=1 fortis-manual-os \
  fortis update-commit "$SHA" /tmp/local-node-release
```

Use this variant when `SHA` is a full 40-character Git commit. For a
working-tree build with `source_commit=unknown`, use the folder command
above. [Commit release workflow](https://github.com/FortisNet/node-os/blob/main/docs/releases.md#install-a-build-by-git-commit)

## 6. Check the running node

```sh
docker ps --filter name=fortis-manual
docker top fortis-manual-os -eo pid,user,args
docker logs --tail 30 fortis-manual-os
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/healthz
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/health.json | python3 -m json.tool
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/node.json | python3 -m json.tool
grep -E '^(version|sha256)=' "$RELEASE/manifest"
```

- Docker should show both containers running. In `docker top`, look for
  the orchestrator, `crun` and the `fortis-node` worker. The worker runs as
  user ID `10001` inside the host.
- `/healthz` checks the node's HTTPS endpoint. `/health.json` should
  report `"status": 200` and the node's state should be `"serving"`.
- In `/node.json`, compare `running.version` and `running.sha256` to the
  two lines printed from your local manifest. A match confirms the node
  serving HTTPS is the release you just built.

To check the worker's sandbox, read its Linux process status from inside
Node OS. Expect UID `10001`, an all-zero `CapEff` (no effective Linux
capabilities), and `Seccomp: 2` (the system call filter is active).

```sh
docker exec fortis-manual-os sh -ec '
  worker=$(cat /var/lib/fortis/state/run/fortis-node/pid)
  grep -E "^(Name|Uid|CapEff|Seccomp):" "/proc/$worker/status"
'
```

In Docker Desktop, open **Containers** and select **fortis-manual-os** to
see its logs. You can also open the [Node OS status page](https://127.0.0.1:18443/)
and the [node dashboard](https://127.0.0.1:18443/dashboard). A browser can
show a certificate warning because the authority is local to this lab.
Use the HTTPS URL with port `18443` directly. Once the node is serving,
its HTTP redirect points to the standard HTTPS port `443`, while Docker
publishes that container port on `18443` on your computer.
The curl commands explicitly trust the lab certificate with `--cacert`.
For the full-screen terminal console, run
`docker exec -it fortis-manual-os fortis` and press `q` to exit.

On the status page, copy the DID and machine ID from **Node Identity**.
The orchestrator starts `fortis-keyd` on boot, and the service stores its
keys in the `fortis-manual-data` volume. Run
`docker restart fortis-manual-os`, wait for the HTTPS health check to
succeed again, and reload the page. Both values should match what you
copied before the restart.

## 7. Switch a service off and back on

With a fresh lab and no service overrides, the status page should show
all eight services enabled. The node's own report is `/node-services.json`.
Node OS uses it to populate the `services` array in `/node.json`.
Open `https://127.0.0.1:18443/networks` in your browser to view the
node's Network catalog service page.

```sh
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/node-services.json | python3 -m json.tool
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/api/v1/networks | python3 -m json.tool
docker exec fortis-manual-os fortis service off networks
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/node.json | python3 -m json.tool
curl -sS --cacert "$LAB/ca.pem" -o /dev/null -w 'Network catalog HTTP %{http_code}\n' \
  https://127.0.0.1:18443/api/v1/networks/catalog
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/healthz
```

`Network catalog` should now have `"enabled": false`, its API should
return 404, and health should still succeed. The service page stays
available and `GET /api/v1/networks` now lists no operations. Restart the container and
wait for health to succeed again. Check `/node.json` to confirm Network
catalog is still off. Restore it and look for `"enabled": true`.

```sh
docker restart fortis-manual-os
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/healthz
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/node.json | python3 -m json.tool
docker exec fortis-manual-os fortis service on networks
curl -fsS --cacert "$LAB/ca.pem" https://127.0.0.1:18443/node.json | python3 -m json.tool
```

If the first health check after restart fails, wait a few seconds and
retry it before continuing. The enabled catalog API returns 401 to a
request without a device credential. [Service IDs and example routes](node-home.md#service-list)

## 8. Clean up when you are done

Leave the containers running if you want to keep exploring. The following
commands stop and remove this lab. Removing its data volume deletes this
test node's database. Keep the release directory if you want its build
reports and manifest for reference.

```sh
docker stop fortis-manual-os
docker rm fortis-manual-os
docker rm -f fortis-manual-authority
docker volume rm fortis-manual-data fortis-manual-ca
rm "$LAB/signing-key.pem" "$LAB/release-public.pem" "$LAB/ca.pem"
rmdir "$LAB"
```

To trace the path through the code, read the Node OS
[first-boot walkthrough](https://github.com/FortisNet/node-os/blob/main/docs/first-boot.md)
and its [manual installation procedure](https://github.com/FortisNet/node-os/blob/main/docs/releases.md#by-hand).
For the node's side, see the [native runtime contract](native-runtime.md)
and [how the node reports its installed release](node-updates.md).

## Optional Ethereum balance evidence check

After installing a node build that includes the Ethereum pilot, follow
the [provider evidence operator guide](provider-evidence-plan.md#operator-setup)
to put the protected RPC profile and checkpoint files in the node's
`/data` mount. The guide includes the wallet steps and a local HTTPS
fixture test that exercises fallback and proof verification without
waiting on external providers.
