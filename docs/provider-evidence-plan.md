# Provider independence and data evidence plan

**Status: proposed.** Keep the current wallet API available during provider
outages and make it clear where data came from. Deliver operator-configured
fallbacks first. Introduce independently checkable evidence for one chain
read after the fallback behavior is proven.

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

## Proposed architecture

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

## Delivery order

1. **Configurable upstreams and failure handling.** Validate one chain
   profile with two independently administered RPCs, a misconfigured
   chain, a timed-out primary, and both sources unavailable. Exercise
   the existing price fallback fixture with stale data, rate limiting,
   and out-of-coverage assets. Check that health and unrelated services
   remain responsive under any single-provider outage.
2. **Source and freshness in the wallet.** Preserve the previous wire
   contract and add opt-in evidence. Show last-observed time and stale
   or unavailable status for selected prices and balances. Confirm that
   cached results from a fallback keep their original source and that
   neither upstream requests nor credentials appear in public logs.
3. **Independent proof pilot.** Use recorded valid and invalid proof
   fixtures and one separately trusted real finalized header. Verify the
   proof end to end in the wallet for the chosen account balance. Report
   success, unavailable proof, and verification failure separately.
4. **Publish pilot measurements.** Track success and latency per service,
   cache age, failover time, and fallback usage. Publish the tested
   combinations of network and provider before extending to more chains
   or services. Keep the diagnostics bounded and aggregated.

The release gate for the first phase is a node that keeps answering wallet
reads within configured budgets when a provider fails, preserves the
meaning and source of cached data, and behaves predictably on older
wallet builds.
