# Provider independence and data evidence plan

**Status.** The Ethereum mainnet balance pilot is implemented. Operators
can configure ordered RPC fallbacks, and FortisWallet can check source and
freshness or verify a native ETH balance against a separately supplied
finalized checkpoint. Spot prices keep their existing fallback and
freshness rules.

## Operator setup

### Configure the RPC profile

Create a text file that the node process owns with mode `0600`. Each line
has a public source ID, a public operator group, a capability, and an HTTPS
JSON-RPC URL, separated by spaces. List the preferred endpoint first. For
example, replace the reserved example URLs with endpoints you operate or
subscribe to.

```text
my-rpc operator-a proof https://rpc.example.net/v1/your-key
backup-rpc operator-b read https://rpc.example.org/ethereum
```

Use lowercase letters, digits, underscores or hyphens in IDs and groups.
Use the same group for endpoints operated by the same organization or backed
by the same infrastructure. A `read` endpoint gets ordinary balance requests.
A `proof` endpoint also receives `eth_getProof`. Profiled balance reads and reported evidence use
the hash-based block selector from [EIP-1898](https://eips.ethereum.org/EIPS/eip-1898).
A proof endpoint must serve the state at the chosen checkpoint. Keep keys
in the file, including keys supplied through a URL path or query string.

On a standalone node, set `FORTIS_ETHEREUM_RPC_PROFILE_FILE` to the absolute
path before you start the process. Enable Wallet & chain data with
`FORTIS_NATIVE_ADDRESS_CANARY=1` and set `FORTIS_CA_BUNDLE_PATH` to the
trusted CA bundle for upstream HTTPS. On Node OS, enable the `wallet`
service and place the file in the
persistent directory mounted as `/data` inside the node sandbox, with the
sandbox user's ownership. Pass the **in-sandbox path** to the environment
manager.

```sh
printf '%s\n' /data/ethereum-rpcs.conf | fortis env set FORTIS_ETHEREUM_RPC_PROFILE_FILE
```

For a Docker-hosted Node OS, run the part after the pipe as
`docker exec -i YOUR_NODE_OS_CONTAINER fortis env set FORTIS_ETHEREUM_RPC_PROFILE_FILE`.
The setting survives signed node updates. The node loads profile and
checkpoint files at startup. Changing an environment setting through
`fortis env set` restarts a running node. If you edit a file at the same
path, run `fortis stop` followed by `fortis start`. Repeating the same
path leaves the process running with the configuration it loaded earlier.
Files under `/data` are included in Node OS database backups, which contain
credentials when the profile does. The profile applies to Ethereum
balance reads. Other wallet routes use their existing
providers. An unset profile keeps the catalog RPC for ordinary reads.
[Node OS environment management](https://github.com/FortisNet/node-os/blob/main/docs/operating.md#node-environment-settings)

### Configure a finalized checkpoint

For proof mode, obtain the finalized execution block from your own
validated Ethereum execution and consensus clients, or from a light client
that verifies finality and binds it to the execution header. Record its
block number, block hash, state root and original block timestamp from
that validated source. The source you rely on for the checkpoint should
be independent of the RPC supplying the account proof.

Put one line in a second protected file. The layout is below. Use the
actual values, with lowercase hex for the block number, hash and state
root. Convert the execution block's Unix timestamp in seconds to decimal
milliseconds by multiplying by 1,000.

```text
1 BLOCK_HEIGHT_HEX BLOCK_HASH_HEX STATE_ROOT_HEX BLOCK_TIMESTAMP_MS
```

Set `FORTIS_ETHEREUM_CHECKPOINT_FILE` to this file's absolute path and
start the node. On Node OS, use the same environment command with the
checkpoint path and setting name. The pilot accepts a checkpoint up to
one hour old and rejects future timestamps. Replace it and restart as
needed. The pilot uses a manually supplied checkpoint and has no automatic
light-client synchronization. For device-side verification, supply the
checkpoint to FortisWallet through your independently trusted channel.

### Read and verify the balance

With a wallet device token, call the authenticated JSON endpoint. Use
`mode=reported` for a live report or `mode=proof` to require verification.

```text
GET /api/v1/wallet/networks/eth-mainnet/addresses/{address}/balance-evidence?mode=proof
```

On the Ethereum tab of a FortisWallet wallet, tap the **Balance checked**
or **Price checked** line, then **Check Ethereum balance evidence**.
**Read provider report** shows the serving source and observation and
block times. To verify the proof on the device, paste the checkpoint
and tap **Verify on device**. This action shares the wallet's public
address with the selected FortisNet Node and any RPC provider it tries. It does
not change the wallet's normal balance refresh or spendable amount.

| Result | Meaning |
| --- | --- |
| `provider-reported` | One RPC returned the balance at the reported canonical block hash. |
| `proof-verified` | The node derived the wei amount from the account proof under the configured finalized state root. The wallet can repeat this check against its independently supplied checkpoint. |
| `accountExists: false` | A valid proof showed the account is absent from that block's state. The verified amount is zero. |
| HTTP 503 with `status: unavailable` | The requested evidence could not be established. The reason distinguishes an absent or expired checkpoint, an unavailable provider or proof, and a rejected proof or header. The response has no balance. |

The evidence route is uncached. It reports a stable source ID, operator
group, observation time, chain, block reference and block time. Built-in
RPCs report their public hostname and no operator group. The regular
balance endpoint and its JSON and Protobuf formats remain compatible.
A cached regular balance keeps the source and observation time of the
successful read that populated it. Prices use the existing
[spot fallback and freshness policy](price-provider-fallback.md).

### Repeat the integration checks

From the node checkout, build the native test server and run the local
HTTPS fixtures.

```sh
make -j8 build/fortis_node_address_route_test
python3 tests/ethereum_balance_evidence_test.py build/fortis_node_address_route_test
```

From the FortisWallet `app` directory, run the client and dialog tests.

```sh
flutter test test/ethereum_balance_evidence_test.dart
```

The recorded WETH account and an absent address are checked against
Ethereum mainnet block 26,517,712. The [Lodestar consensus response](https://lodestar-mainnet.chainsafe.io/eth/v2/beacon/blocks/15757728)
reported the execution block finalized and non-optimistic. The execution
header was cross-checked via Flashbots, and the proofs came from PublicNode.
The tests pin those bytes and freeze the clock near the block time. They
also exercise a primary timeout, fallback mid-snapshot, chain or genesis
mismatch, both providers unavailable, stale data, and rejected proofs.

A separate live smoke test ran a local production node with Flashbots
and PublicNode in its profile. PublicNode answered both evidence modes
in under two seconds per request in that run. FortisWallet also verified
a live PublicNode account proof from that local node against a separately
supplied Lodestar finalized checkpoint at block 26,517,744. This is a
functional check from one machine. Production latency and fallback rates
need measurements across multiple runs and operators.

## What exists today

The node already has provider lanes, bounded work queues, circuit breakers,
and stale or missing results when upstreams fail. Spot results already
identify the source and observation time. Chain views can carry a source,
block reference and finality label. An ordinary RPC response still depends
on what the selected RPC reports. The wallet's local cache and upstream
data provenance solve different problems.

[External providers](architecture.md#6-external-providers) ·
[Spot price fallback](price-provider-fallback.md) ·
[EVM chain reads](../src/chains/chain_evm.cpp)

## Architecture and rollout

```mermaid
flowchart LR
    S["Wallet-facing service"] --> P["Operator provider policy"]
    P --> L["Existing provider lanes and deadlines"]
    L --> A["RPCs or data providers"]
    A --> V["Validate result and record evidence"]
    V --> C["Cache with original source and observation time"]
    C --> R["Existing response or opt-in evidence response"]
    R --> W["Wallet"]
```

**Provider policy.** Start with one EVM network and existing spot-price
fallbacks. Configure ordered, service-specific upstreams at node startup.
Give each upstream a public source ID, an operator group for measuring
independence, chain or asset coverage, and capabilities such as historical
reads or proofs. Validate chain identity before admitting an EVM upstream.
Preserve today’s built-in configuration for existing installations and
allow an operator to select an explicit profile. Pass credentials through
protected files. Keep endpoint URLs, credentials and user queries out of
public diagnostics.

The first profile uses the existing public HTTPS transport rules. A
self-hosted private RPC can follow through an opt-in, narrowly scoped,
operator-administered transport or proxy with a fixed destination and
egress policy. A wallet request must never supply a destination. Review
that path separately before allowing private destinations.

**Fallback.** Reuse provider lanes, coalescing, quotas and circuit
breakers. Classify transient transport errors, throttling, malformed
responses and unsupported operations separately. Respect the original
route deadline and cap work per request. Fallback must preserve the chain
and asset identity and the operation’s semantics. Do not send the same
wallet query to multiple upstreams just to label it as corroborated.
Where a read uses multiple calls at one block, retry that read as a unit
and use one block reference per returned result. Keep existing stale
cache policy. A failed or missing result does not become zero, and serving
a cached result does not advance its observation time.

**Evidence.** Track origin and freshness independently of how the content
was verified. Start with an additive, opt-in response or a separate
documented endpoint in the same API major version. Introduce an evidence
response only after testing older JSON and Protobuf clients. Include the
stable source ID, observation time, cache state, and where applicable
chain ID, block height, block hash, and finality. A cached result retains
the evidence that originally accompanied it.

| Evidence | Meaning |
| --- | --- |
| Provider-reported | One provider returned the value and the node validated its shape, identity and freshness. |
| Corroborated | Independently operated sources matched on the same chain and block or on a comparable market observation. Sources behind a shared backend count as one. Disagreements remain visible. |
| Proof-verified | A verifier checked the value or absence against an independently trusted chain commitment. Include the trust-anchor method and enough evidence for a capable client to verify it independently. |

### First proof-backed read

Use one Ethereum native account balance. Obtain an account proof with
`eth_getProof` for a selected finalized block. Verify it against the state
root of that block, and derive the balance from the verified account
record. Use a separately trusted finalized execution header from an
operator's validated chain client, or from a consensus light client
that validates finality and binds the execution header to it. A header
returned only by the same untrusted proof supplier cannot establish
independent verification. Start with a pinned, independently verified
header in fixtures, then document how a real operator configures the
trust anchor.

The first surface covers only native account balance for that network.
Tests must distinguish an account proved absent from an unavailable
proof, and reject tampered proofs, a mismatched state root, a wrong chain
or address, and stale or insufficiently finalized references. If the
client explicitly requests proof and proof is unavailable, return an
explicit unavailable result. Ordinary reads can continue with their
normal evidence labels.

[EIP-1186 account proofs](https://eips.ethereum.org/EIPS/eip-1186) ·
[Ethereum light-client sync protocol](https://ethereum.github.io/consensus-specs/specs/altair/light-client/sync-protocol/)

### Wallet privacy

A node operator and selected upstream can observe data sent to them.
Document which reads may disclose wallet addresses to the operator or
provider. AI has a separate data flow. Document the destination,
conversation and portfolio context sent, and applicable retention before
enabling it for a public pilot. AI requests must go only to the configured
provider for that conversation. Exclude automatic cross-provider replay of
AI messages from the initial rollout.

[AI message attachments](ai-message-attachment.md)

## Delivery scope and follow-up

1. **Configurable upstreams and failure handling.** The pilot uses the
   existing HTTPS provider lanes and caps the whole operation and each
   provider attempt. The node checks chain ID and genesis before sending
   an address. The regular Ethereum balance read and its existing
   stale-while-revalidate cache remain the compatibility path.
2. **Wallet evidence.** The optional Ethereum dialog displays source,
   observation time, block time and unavailable status. The existing price
   details also display retained source, stale prices and missing prices.
3. **Independent proof.** The integration fixture exercises a finalized
   mainnet header from a separate operator and account inclusion and
   absence. The node and the wallet each verify the account branch against
   the state root and distinguish unavailable evidence from failed verification.
4. **Production pilot measurements.** Collect aggregate success and latency
   per service, cache age, failover time and fallback usage before widening
   the rollout. Use two independently operated RPCs and a separately
   validated checkpoint source. Private RPC transport, automated checkpoint
   rotation, and evidence for other chains remain follow-up work.
