# Kraken USD price fallback

The node uses Kraken recent trades as an independent USD price source.
The reviewed [coin ID registry](../src/providers/coin_id_registry.h) maps the
existing mobile IDs to Kraken request pairs and exact response keys. Kraken
can use a different key in the response, such as `XXBTZUSD` for `XBTUSD`.

With the price snapshot enabled (the default; see [price-snapshot.md](price-snapshot.md)), the backend samples the six snapshot
coins every 20 seconds and a curated set of popular coins about once a minute,
through the existing bounded Kraken lane. The legacy spot fallbacks for TRON,
Avalanche and Toncoin also work when the snapshot is disabled. With the
snapshot enabled, other registered Kraken markets are eligible for spot
fallback too.

Requests use verified HTTPS and require no API key. The sampler writes an
independent latest sample for each coin and source. A failed sample leaves the
prior row in place. The dashboard keeps the row for up to 24 hours and labels
its freshness. [Kraken recent trades](https://docs.kraken.com/api-reference/market-data/get-recent-trades)

## Execution

- After DefiLlama and CoinGecko, a flight (the shared provider work for one set of IDs) can try Kraken once. It keeps its waiting callers, cancellation, admission limits and original deadline.
- Quotes that CoinGecko did supply are kept. Kraken is asked for eligible IDs that are missing from the current spot request. The independent sampler has its own schedule.
- An ID that is eligible for fallback is not written to the cache as missing before the fallback has finished.
- A refusal by the CoinGecko lane or its circuit breaker also starts the fallback.
- Expiry of the original deadline, or shutdown, stops the work. When both providers fail, the normal cache policy decides the answer: a stale value if one exists, otherwise missing.

| Limit | Value |
| --- | --- |
| Lane | One request a second, burst one, one in flight, 20 queued, five-second queue timeout |
| Request | One market per request, one attempt, five-second transport timeout |
| Response size | 8 KiB |

## Checks on a trade

The node accepts a Kraken answer only when:

- the provider's error array is empty;
- the answer contains the exact requested market and one trade;
- the price is a positive finite decimal;
- the trade has a numeric timestamp that is not in the future and at most five minutes old.

It rejects duplicate required keys and malformed or oversized responses. A failed fallback never creates a negative cache entry. The node does not substitute zero, a stablecoin price or a relabeled old quote.

## Result

- The quote's `source` is `kraken`, in the first response and in later cache hits.
- The price is the latest accepted trade on one exchange. It is not a market-wide average.
- The node stores the trade timestamp as the provider observation time. Spot and snapshot cap freshness at five minutes after the trade. The on-demand cache uses a 30-second deadline. The independent sampler uses 45 seconds for core coins and 90 seconds for the other registered coins.
- The node reports no 24-hour change or volume for these quotes.
- JSON and protobuf formats and the stored quote format are unchanged.

## Tests

- `tests/kraken_price_test.cpp` covers the mappings, request bounds, a missing CA configuration, malformed, error and duplicate responses, invalid decimals, timestamp overflow, the age limits, future timestamps, input bounds and wrong markets.
- `tests/spot_provider_owner_test.py` runs the owner against local HTTPS fixtures with a generated CA: partial CoinGecko success, concurrent callers sharing one fallback, quota rejection, a malformed fallback answer without negative caching, a successful retry, stored source and timestamps, protobuf reads from a warm cache, an unsupported fiat currency, and cancellation and shutdown during a fallback request.

The release build runs the same HTTPS fixture against the release objects ([native-runtime.md](native-runtime.md#build)).
