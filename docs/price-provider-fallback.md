# Spot price fallback and incorrect IDs

The node asks DefiLlama first for supported USD spot prices, then uses CoinGecko for the IDs that still need a quote. This document covers provider selection, limits, and the checks each quote must pass. It also describes the public list of rejected coin IDs. Developers who work on `src/prices` or `src/providers`, and operators who investigate missing or stale prices, need it.

[kraken-price-fallback.md](kraken-price-fallback.md) describes the Kraken fallback in detail.

## Principles

- A spot request keeps its canonical ID, fiat currency, device authorization, quota, deadline and cancellation through every step. A fallback never extends the caller's deadline.
- Concurrent requests for the same IDs share one unit of provider work, called a flight. A flight moves to each fallback provider at most once.
- An unavailable, stale, low-confidence or missing DefiLlama quote can fall back to CoinGecko. A failed CoinGecko lookup or an omitted USD quote can fall back to Kraken or MEXC for eligible assets.
- Assets are matched by explicit ID or by exact contract address. Ticker symbols are never matched.
- DefiLlama and the exchange fallbacks supply USD prices. CoinGecko continues to handle the other fiat currencies it supports.
- An asset that no provider covers stays unavailable. It is listed as missing and is never reported as zero.

## Fallback order

| Step | Provider | Covers |
| --- | --- | --- |
| 1 | DefiLlama | USD for canonical coin IDs through the `coingecko:ID` namespace and for ERC-20 contracts on supported chains |
| 2 | CoinGecko | IDs still missing a usable USD price, assets without a DefiLlama mapping, and supported non-USD requests |
| 3 | Kraken, recent trades | TRON, Avalanche and Toncoin. With snapshots enabled, the reviewed coin registry supplies additional markets |
| 4 | MEXC, recent trades | Wiki Cat only (see below) |

Jupiter, Vestige, TronScan and Robinhood price paths are separate from CoinGecko and are not part of this chain.

For ERC-20 contracts supported by the spot route, DefiLlama is asked with an explicit chain mapping and the exact canonical address. The mapped chains are Ethereum, BSC, Arbitrum, Optimism, Polygon, Avalanche, Base, Cronos and XDC. Other supported chains use CoinGecko.

## DefiLlama

Requests go to `coins.llama.fi` over verified HTTPS without credentials ([provider API description](https://api-docs.defillama.com/llms-free.txt)).

| Limit | Value |
| --- | --- |
| IDs per request | 15 requested IDs; 16 provider keys including one internal conversion rate |
| Response size | 64 KiB |
| Queue and transport budget | One attempt within half the time left on the original request, up to five seconds |
| Lane | Two requests a second, two in flight, 32 queued |

The lane budget is the node's own conservative choice, not a limit stated by DefiLlama. For foreground requests, the node collects unresolved IDs across the
DefiLlama batches so CoinGecko can use its larger batch size.

A quote is accepted only when it has the exact requested key, a finite positive price, a confidence of at least 0.9 and a provider timestamp that is at most five minutes old and not in the future. The node stores the provider's observation time and the source `defillama` with the quote and its price series.

A missing, stale or low-confidence DefiLlama quote leaves the ID eligible for CoinGecko. DefiLlama spot quotes supply a price and timestamp. The 24-hour change and volume fields may be absent.

For unregistered USD assets, two successful provider replies without a
usable quote start a 60-second retry cooldown. The cooldown is bounded and process-local. Spot can still serve
a price already in cache. Transport failures, rate limits and invalid
provider replies leave the asset eligible for a later retry.

## Wiki Cat through MEXC

Wiki Cat has one additional fallback because its DefiLlama quote can be older than the five-minute limit; one probe found it about 28 minutes old. The MEXC market `WKCUSDT` is bound to the ID `wiki-cat` and to the exact BSC contract `0x6ec90334d89dbdc89e08a133271be3d104128edb`. No other ID, chain or ticker maps to this market.

- A DefiLlama request for this asset also asks for `coingecko:tether`, to learn the USDT/USD rate.
- If DefiLlama and CoinGecko leave Wiki Cat without a quote and the USDT/USD rate is fresh, the flight makes one MEXC request: 8 KiB response limit, five-second timeout, lane of one request a second, one in flight, eight queued.
- The price is WKC/USDT × USDT/USD. Both observations must be at most five minutes old and not in the future. The result carries the older of the two timestamps and the source `mexc-defillama`.
- USDT is never assumed to equal one dollar.
- The USDT/USD rate is used only inside the flight. It is not added to the caller's result and is not stored as if it had been requested.

The identity of this market was checked against [CoinGecko's Wiki Cat page](https://www.coingecko.com/en/coins/wiki-cat), [MEXC's Wiki Cat page](https://www.mexc.com/price/WKC) and the [MEXC recent trades API](https://www.mexc.com/api-docs/spot-v3/market-data-endpoints/recent-trades-list).

## Background refresh

A warm thread refreshes the six core coins and up to six recently requested contract IDs every five seconds, when an entry is within 20 seconds of expiry. It submits this work to the same spot owner as foreground requests, so refresh uses the same lanes, fallbacks and deadlines. A CoinGecko cooldown does not stop refresh through the independent fallback lanes. A refresh never extends the timestamps of an old quote. The warm thread stops before the owner and the stores are destroyed.

## Incorrect coin IDs

The error page has a read-only section, `/errors#incorrect-coin-ids`. It lists two kinds of event:

- a price ID with invalid syntax;
- a `404` from CoinGecko for the profile lookup of one specific coin ID.

The second kind means that the provider rejected that exact lookup. It needs investigation; it does not prove that the asset does not exist. Lists, contract routes, history requests, query values and malformed identifiers are not counted as evidence about one coin ID. HTTP 429, 5xx, transport failures and empty batch results are reported separately.

Only IDs from the node's public catalog are shown by name. Other rejected identifiers are counted without their text, because a mistyped request could contain a wallet address or a credential. Counts and first and last times survive a restart. There is no endpoint to correct an ID.

## Tests

- `tests/defillama_price_test.cpp`, `tests/kraken_price_test.cpp` and `tests/mexc_price_test.cpp` cover request bounds, malformed, duplicate and oversized replies, missing and low-confidence quotes, timestamp limits, unsupported identities and the separation of credentials.
- `tests/spot_provider_owner_test.py` and `tests/price_fallback_warmer_test.py` run the owner against local HTTPS fixtures with a generated CA. They include a provider `429` followed by the CoinGecko lane's cooldown, during which the fallback must still answer.

An HTTP 200 from the price route is not proof of coverage. Tests and probes check the returned IDs, the `missing` list and freshness.

## Discovery budget and identity evidence

A spot flight for an unfamiliar ID uses the discovery budget when it is
first queued. Other requests joining that flight reuse the attempt. The
spot owner admits up to 128 new flights per device and 512 per node in a
one-minute window. At most two discovery-only batches or groups can run at a
time. Known assets and cached refreshes are scheduled ahead of discovery.
IDs that cannot be admitted use the existing `missing` field.

A contract market is identified by its chain and exact address. CoinGecko
prices are taken only from the matching address in the requested platform;
DefiLlama prices must match the exact chain and address key. Node saves
the source and verification time in an identity record that outlives
individual quotes. Token details cache the display name and ticker
separately and reject contract metadata that supplies a conflicting address
or platform. These checks establish a provider mapping. Confirm issuer
addresses independently when deciding whether a token is official.

### Disable an incorrect asset

Stop the node and run the command with the same `FORTIS_KV_DIR` and
`FORTIS_KV_DURABILITY` as the node:

```sh
fortis-node token disable 'eip155:1:erc20:0x1111111111111111111111111111111111111111'
```

The command acquires the storage locks, records a durable disable marker,
and removes cached spot quotes, source samples, and the latest series
values for the asset across fiat currencies and recognized chain aliases.
It checks both storage layouts if a separate price store exists. Restart
the node after the command succeeds. The asset appears in the mobile spot
response as `missing`. Token pages retain identity information and suppress
pricing while disabled. Historical candle records stay available for
offline review and are excluded from the prices history routes.
