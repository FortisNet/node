# Signed service registration

A Node OS host advertises an enabled service to a directory. The first profile
is a managed FortisWire IPv4 internet exit. Node's HTTP application has no
new listener, VPN credentials or private keys. Its companion runs under
Node OS init. The directory publishes a node automatically after its first
accepted healthy report. The account service still controls device access.

## Trust and eligibility

- An operator approves the DID, machine and three runtime public keys through
  a separate authenticated channel. An arbitrary machine can generate its own
  keys. Accepting keys from the registration request would let anyone publish
  a VPN exit. A new identity or machine needs fresh approval.
- [registration.h](registration.h) and the directory policy set `minimumVPNOS = "0.9.0"`.
  The directory is authoritative. Numeric major, minor and patch components
  are mandatory. Previews, build suffixes and leading zeroes fail. Update the
  sender and [directory](https://github.com/FortisNet/vpn-page/tree/main/directory)
  together, update floor tests and run the interoperability check before raising this value.
- The sender checks the image orchestrator version in /etc/fortis-image, the
  selected Node manifest, the gateway character device and a managed
  `paid-exit` or `token-exit` configuration. Even an eligible OS needs the FortisWire package, working
  kernel driver, active exit and fresh monitoring. Hardware and version
  information are signed host reports. A compromised host can misreport them.
  The directory does not perform measured boot or hardware attestation.
- The directory checks the approved public IPv4 against the POST source.
  Caddy must overwrite X-Real-IP and exclusively control access to the Unix
  socket. Gateways need matching IPv4 egress. A proxy, NAT or reserved IP
  with a different outbound address requires separate qualification.
- Only the compact service listing is sent to ordinary clients. Anyone can
  explicitly request the public DID, coarse host details and availability over HTTPS
  with the header `X-Fortis-Details: 1`. Keep confidential data out of location
  fields. Machine serials, local addresses and keys are never listed.

## Install and approve

1. With sibling node and node-os checkouts, run `make all` and `make test`
   here using C++23 and the Node OS build dependencies. Set NODE_OS and
   BUILD to absolute paths for other layouts. For interoperability, run
   `make fixture FIXTURE=/tmp/PRIVATE_DIRECTORY` with a fresh mode 0700
   directory. Use the resulting public registration fixtures in the
   [directory tests](https://github.com/FortisNet/vpn-page/tree/main/directory).
   Keep the disposable key store local and delete it after the test.
2. On Linux x86-64 run `make package OUT=/tmp/registration-package` with a new
   destination. The output is unsigned. Have the offline release process
   sign SHA256SUMS as SHA256SUMS.sig with the Node OS release key. Verify
   the signature and record the manifest SHA-256 in reviewed release inputs.
   Supply FORTIS_REGISTRATION_PACKAGE and FORTIS_REGISTRATION_MANIFEST_SHA256
   to the Node OS direct VM image builder alongside the existing signed
   FortisWire package and pin. The default image has no registration package.
3. Provision a [managed gateway](https://github.com/FortisNet/node-os/blob/main/docs/fortiswire-managed-gateway.md)
   including firewall, issuer, leases and a qualified public exit. Use
   `paid-exit` in /var/lib/fortis/fortiswire/gateway.conf. Only use `token-exit`
   in an isolated ticket-capable pool with compatible monitoring. The signed
   report does not negotiate client ticket support. Reserve UID/GID
   10009 for the network child. Ensure working DNS, trusted HTTPS roots
   and synchronized clocks. Configure independent exit and DNS monitoring
   to feed [fortis-receipt](https://github.com/FortisNet/node-os/tree/main/tools/fortiswire/discovery)
   frequently enough for the 20-second freshness limit. Never manufacture
   a passing receipt just to get a listing.
4. On the host run `/usr/libexec/fortis/fortis-register identity` as root.
   Confirm its DID against the node inventory. Transfer the two public
   fields over verified management access. Add them to a directory.json
   entry alongside the following example fields. Omit the legacy publicKey.

   ```json
   {"id":"lon-test-01","location":"London, UK","ipv4":"138.68.172.190","vpnReady":true}
   ```

   Use a unique id, IPv4 and DID. Location must match city and two-letter
   country code. London, UK is also accepted for GB. Approve vpnReady only
   after the issuer can allocate working slots on this gateway. Reload by
   restarting the directory. See the [directory build instructions](https://github.com/FortisNet/vpn-page/blob/main/test-stack/README.md).
5. Install /etc/fortis/registration.json as a root-owned regular file,
   mode 0600, with operator-verified geography.

   ```json
   {"id":"lon-test-01","country":"GB","region":"England","city":"London"}
   ```

   With /etc/fortis/fortiswire.enabled present, init supervises both
   gateway and agent. Check /var/log/fortis-registration.log for HTTP 204.
   Confirm the public listing and test an authorized device, tunnel DNS
   and public exit address separately. Listing alone grants no user access.
6. To stop advertising, remove registration.json. To revoke approval remove
   the directory entry and restart the directory. Revoke leases separately
   for active clients. For rollback keep the previous verified image and
   matching directory configuration. A directory restart clears all leases
   for discovery only and rotates the challenge.

## Wire contract

GET /api/nodes returns a per-process random 128-bit X-Fortis-Directory-Epoch
in lower-case hex. The C++23 agent requests only this value with X-Fortis-Challenge set to 1. Cache it until a 403. Every five to ten seconds the agent submits
a compact JSON envelope to https://vpn.fortisnet.io/api/nodes/register
with Content-Type application/vnd.fortis.service+json. The body limit is
10,240 bytes. The canonical record uses the field order in [record.cpp](record.cpp),
default escaping and no final newline. Both implementations reject invalid
profile fields. The receiver re-encodes the envelope and requires byte
equality to exclude unknown fields, repeated names and alternate encodings.

The common record includes version, audience, epoch, id, ipv4, issuedAt,
node, cpuPercent and service. Node includes DID, OS and Node releases,
kernel, geography, architecture, CPU model, logical CPUs, RAM and state
filesystem capacity in MiB. The VPN profile supplies FortisWire, first UDP
port 41202, 1–32 slots, free slots, check time and readiness. Slot assignment
remains private. To add another service, define its own audience, eligibility
rules, health evidence, permission and client rendering before accepting the
new type. Unknown profiles fail closed.

The proof is standard Base64 of three length-prefixed keyd stamped signatures
over the same record under service.registration.v1, in ML-DSA-87, SQIsign-V,
secp256k1 order. Lengths are unsigned big-endian 16-bit bytes. The pinned
identity uses the same framing for the DID manifest, machine statement and
three public keys. The verifier checks the manifest DID, root-signed machine
statement, account key, machine stamps, increasing sequences, signing times
within ten seconds after issue and all signatures. The PQ runtime keys are
pinned separately from the manifest roots. A directory restart invalidates
old proofs. Each accepted issuedAt must strictly advance for that node.

The directory allows up to five seconds of positive clock skew and hides
future reports until their time. Health and issue ages must be below 20
seconds. Loss of health triggers a signed withdrawal. A stopped host expires
without further traffic. A healthy full node reports zero free slots.
Verification runs outside the listing lock with two concurrent helpers and
a two-second timeout. HTTP 400 indicates malformed or ineligible data, 403
indicates rejected approval, freshness or proof, 503 indicates verifier
saturation and 204 confirms acceptance. Monitor signing-log disk usage.
At ten-second intervals a continuously healthy host signs 25,920 times per day.

## Monitoring samples

The optional integer `connectedClients` follows the probe fields in the
signed service record. It counts live customer tunnel interfaces, including
standbys. Zero is a valid reading. Omit it when unknown or stale. Reject a
count outside zero through the configured slot count. Never derive it from
`availableSlots`, which measures allocation capacity.

A ready health receipt can include probeRttMs and probeLost together.
The monitor sends three DNS probes through the tunnel and reports a delay
of 1–500 milliseconds and a loss count of 0–3. Total loss requires 500 ms.
Both values are covered by the same registration signatures as readiness.
Older receipts omit both values. The directory assigns the cost after
verification. A node cannot supply its own ranking.

## Shared authentication

Build with a sibling Node OS checkout containing the pinned FortisAuth sources.
Run `make test` and `make all` in this directory. The registration agent checks
the canonical FDM2 manifest before signing. The verifier uses FortisAuth
`VerifyAll` with the directory's pinned identity, the registration label and the
ten-second signing window. Keep the separate directory freshness and epoch
checks. Signature verification alone cannot establish freshness across reports.

Node OS owns key storage, signing sequences and socket access. Node's
registration companion links the same public verification objects through
`native/proof.mk`. Never accept the runtime keys from a registration payload.

## Stage 3.10 optional host summary

The agent reads at most 512 bytes from the trusted root-owned regular file
`/run/fortis-observation`. It starts with a sampler timestamp, then 50 signed
integers (28 in the earlier format). Only the vector values become `service.hostMetrics`. The existing
signature covers the field. The sender drops an absent, malformed, future,
20-second-old or oversized extension. The complete message still has a
2048-byte limit. During upgrades install the directory reader first.

| Array positions | Values |
|---|---|
| 0 | Start of the immediately preceding closed UTC five-minute bucket |
| 1–3 | Used RAM %, mean steal %, maximum steal % |
| 4–7 | Mean RX and TX kbps, RX and TX packets per second |
| 8–11 | RX drops, TX drops, TCP retransmissions, UDP input errors |
| 12–13 | Last admission limit, peak connected tunnels |
| 14–18 | Mean paid, free, dedicated, unknown and pending associations |
| 19–21 | Sample count, distinct bursts, unanswered probes |
| 22–23 | Mean monitor RTT in ms, peak CPU % |
| 24–27 | UDP receive and send buffer errors, RX and TX interface errors |
| 28–29 | CPU and steal in hundredths of one percent |
| 30–34 | Ready seconds, known seconds, draining seconds, minimum limit, missing seconds |
| 35–37 | OOM kills, peak RX and TX kbps |
| 38–43 | Distinct successful burst counts through 10, 25, 50, 100, 250 and 500 ms |
| 44–46 | Softnet drops, connection tracking used and maximum |
| 47–49 | Failed handshakes, storage errors and counter resets |

The directory can retain a fresh summary on a signed withdrawal. This lets an
operator see CPU pressure when an exit is down. It grants no routing rights.
The public listing omits the vector even with the details header. For
example, a ready count of 15 with 300 known seconds means 5% readiness.
Position 31 is the denominator. The last status alone cannot tell this story.

A missing value is -1. A missing field means no usable closed bucket.
Zero is an observation. Burst and miss counts must be missing together or
satisfy 0 ≤ misses ≤ 3 × bursts and bursts ≤ samples. A 10:07 registration
can carry only the 10:00 bucket. Repeated registrations in the same period
carry the same closed summary. The collector deduplicates by gateway and
collection bucket. See [local data](../docs/observability.md) for the distinct
high-resolution format. Never serialize a customer ID, internal worker PID,
individual receipt, address, credential or raw input file in this extension.

## Native VPN transport and service registration

The signed service name remains `FortisWire`. It identifies the VPN service. It cannot attest to a particular DTLS version. The Node registration agent never accepts a VPN handshake and does not link the VPN transport. Keep the gateway certificate, retry state, session keys and packet processing in the dedicated gateway and its driver.

For a DTLS 1.3 rollout, check the installed gateway with `doas fortis vpn protocol` on an updated Node OS controller and verify a managed connection with a matching client before enabling discovery. A healthy registration alone does not establish transport compatibility. Do not infer DTLS support from the Node version or advertise a protocol switch based only on the registration agent build.

### Checking the same enrollment after a reboot

A reboot can change the time in the signed machine statement. Comparing two
complete identity files byte for byte would reject that normal change.

The issuer can run `fortis-proof verify-reboot DID`. Feed standard input two
frames in order, the approved public identity and the current public identity.
Each frame is a two-byte big-endian length followed by the decoded bytes.
Exit status zero requires the same root manifest, the expected DID, two valid
machine statements for the same machine and key, and all three unchanged
runtime keys. Extra bytes or truncated frames fail. This comparison does not
establish initial trust or prove the gateway is online. The caller still checks
the approval fingerprint and the separate VPN public key.

For example, after a power cycle the same machine can present a freshly
signed timestamp. A replacement machine at the same address needs operator
review. Never substitute the replacement's record for the approved frame.


### Renewal timing for a delayed gateway sample

The gateway records when it last proved readiness. The agent signs that time unchanged. Network delay, signing time and the gateway check cycle mean the reading may already be several seconds old at publication.

The next report is scheduled from the start of the current attempt. For health age A in seconds, wait between 5 and 10 seconds, aiming for age 16. A reading aged 3 seconds keeps the normal 10-second cadence. At age 9 the interval is 7 seconds. At age 12 it is 5 seconds. A missing or expired check stays unready and uses the normal interval. This scheduling value is local and never changes the wire format.

The directory expires readiness at age 20 even if the agent is still alive. Repeated or delayed delivery cannot extend the proof. The agent can submit up to twice as often during a stall. Check signing CPU and registration throughput before a wide rollout. The registration test exercises ages 1 through 20. Running nodes need the rebuilt agent through the normal Node OS package process.
