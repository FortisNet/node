# Peer history bundles

[The peer history tool](../scripts/peer_history.py) signs a versioned
manifest and compressed records, encrypts them to a single approved
recipient, and stages data only after checking the pinned publisher,
recipient, source policy, payload checksum, and record schema.

| Dataset | Records |
| --- | --- |
| `token-catalog` | Public token name and symbol, chain and token ID, source and observation time |
| `token-events` | Chain, block height and hash, transaction hash and index, event index and amount in base units |
| `market-observations` | Source, chain and token ID, timestamp, currency, spot price or OHLC candle |

Copy `fortis.kv` from a verified Node OS backup into a scratch directory, then
run `fortis-node peer_catalog SCRATCH_DIRECTORY > catalog.jsonl`. Set the
same `FORTIS_KV_DURABILITY` as the source. The exporter extracts an allowlist
of public token profile fields. Events and market records can be packaged
from an operator-approved JSONL producer. The receiving tool stages these
records for inspection. A chain-aware consumer must verify on-chain claims
against independent chain data before applying them.

## Authorize a peer

Use separate OpenSSL CMS certificates and keys, with RSA certificates for
encryption. Exchange public certificates through a trusted channel. In the
local policy, list each peer's certificate and the datasets and sources it
may exchange. The recipient pins the publisher independently.

```json
{
  "identity": "node-a",
  "certificate": "node-a.pem",
  "peers": {
    "node-b": {
      "certificate": "node-b.pem",
      "sources": {"token-catalog": ["chain-rpc"]}
    }
  }
}
```

Allow only sources you can redistribute. The tool requires Python 3.11 or
newer and OpenSSL. On node A:

```sh
python3 scripts/peer_history.py publish --dataset token-catalog \
  --policy peers.json --peer node-b --key node-a.key \
  --input catalog.jsonl --output catalog-to-b.cms
```

On node B, use `receive` with its own policy and key, `--peer node-a`,
the received file as `--input`, and a new directory as `--output`.

## History window and transfer budget

`publish` and `receive` accept `--months` with 3, 6, 12, or 24 calendar months.
Both default to six. The receiver's window must match the publisher's window.
The window filters event and market records.
The catalog is a snapshot of available metadata with original observation times.

Each encrypted bundle must be smaller than 1,000,000,000 bytes. Use
`python3 scripts/peer_history.py check-budget FILE...` to apply the same
limit across a set of bundles. Automatic peer discovery, bootstrap,
resumable range downloads, and live index updates are future work.
Bootstrap should request bounded ranges and report coverage gaps when the
verified records cannot fit into the combined budget.
