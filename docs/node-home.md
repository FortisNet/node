# Node home page

This document describes the page a node serves at `/`: what it shows, how the list of services is derived, and how to edit and regenerate it. Developers who change the page or its assets, and operators who run a node under their own hostname, need it.

The home page introduces FortisNet and lists the node's interfaces. It links to the live dashboard at `/dashboard` and to request statistics at `/stats` ([node-dashboard.md](node-dashboard.md)). It works without JavaScript and makes no external request: no remote fonts, no CDN.

On a managed host the page at `/` can come from the host instead. If the directory named by `FORTIS_RELEASE_STATUS_DIR` contains `index.html`, the node serves that file unchanged and the built-in page described here is the fallback ([node-updates.md](node-updates.md)).

## Service list

The node reports which service routes it registered. A check mark means
the interface is enabled. Check provider health separately.

| Displayed service | Command ID | Startup setting | Example route |
| --- | --- | --- | --- |
| Price discovery | `prices` | `FORTIS_NATIVE_PRICE_ROUTE_CANARY` | `GET /api/v1/prices/spot` |
| News & media | `news` | `FORTIS_NATIVE_NEWS_CANARY` | `GET /api/v1/news/articles` |
| AI models | `ai` | `FORTIS_NATIVE_AI_CANARY` | `POST /api/v1/ai/conversations` |
| Network catalog | `networks` | `FORTIS_NATIVE_NETWORK_CATALOG` | `GET /api/v1/networks/catalog` |
| Wallet & chain data | `wallet` | `FORTIS_NATIVE_ADDRESS_CANARY` | `POST /api/v1/wallet/sync` |
| Cross-chain quotes | `cross-chain` | `FORTIS_NATIVE_CROSS_CHAIN_CANARY` | `GET /api/v1/cross-chain/providers` |
| Tokenized stocks | `stocks` | `FORTIS_NATIVE_ROBINHOOD_CANARY` | `GET /api/v1/stocks/networks/robinhood/tokens` |
| Dash payments | `dash-payments` | `FORTIS_NATIVE_DASHPAY_CANARY` | `GET /api/v1/dash-payments/names/resolve` |
| Sandboxes | `sandbox` | `FORTIS_NATIVE_SANDBOX_CANARY` | `GET /api/v1/sandbox/sandboxes/{sandbox}` |

All nine services default to enabled in the production executable. Each
startup switch accepts `0` to disable the service or `1` to enable it.
For a standalone node, pass startup options before the port:

```sh
fortis-node --disable-service ai --disable-service stocks 8788
```

Keep standalone flags in the startup command to apply them on later runs.
Use `--enable-service ID` to override a service set to `0` in the environment.
Run `fortis-node --help` for the IDs. For a managed node, run
`fortis service off ai` or `fortis service on ai` on Node OS. The command
saves the setting, restarts a running node when necessary and checks the
resulting service report.

Routes belonging to a disabled service return 404. Health, device enrollment,
and the service report remain available. Device authorization and provider
requirements still apply to enabled APIs. The executable uses the system CA
bundle when an explicit outbound bundle is absent. AI uses a durable
owner key from node storage on a fresh installation unless an operator
configures a support signing secret. Existing AI conversations that used
an operator-provided secret still require it.

Opening the page makes no provider call and reads no credential and no database row.
The service report at `GET /node-services.json` returns a `services` array
of objects with `id`, `name`, `enabled`, `api` and `page`. Node OS copies
that list to `/node.json` and displays it on its status page and console.
The versioned API directory and browser service pages stay available when
a service is off. Each service page explains its capabilities and links
to the corresponding API operations in `/docs#service-{service-id}`.
The **Available API** sidebar pairs live route discovery with the same
generated OpenAPI contract used by `/docs`. Both pages use the same
browser runner for public reads.
[API paths and service discovery](api-paths.md)

## Service traffic

Every service page includes a traffic chart. It opens on the latest eight
hours and can zoom from 24 hours to 15 minutes. Pick **All service traffic**
or one registered method and path. Select a bar or expand the bucket table
to read the counts, individual HTTP error codes, average request and
response body sizes, duration, and reported cache activity. The **Chart**
selector switches the bars between these metrics for the same time window.

Each bucket is five minutes. Its timestamp is a Unix millisecond value
aligned to the UTC clock. The page displays it in your local timezone.
The current bucket is still filling. **Older** and **Newer** move through
the last 72 hours. History lives only in node memory and starts empty on
restart. A quiet bucket or time before the process started can show zero.

The router combines legacy aliases and dynamic paths under their canonical
route template. For example, two article IDs count toward one news route.
HEAD requests count toward their matching registration, with zero response
body bytes. Sizes count body data only, and duration runs from the start
of request dispatch through the node's completion. Requests that never match
a route, and traffic answered by Node OS during maintenance, do not enter
these charts. The history contains no actual path parameters, query strings,
credentials, or body content.

Cache hits, misses and rows describe the data reported by instrumented
handlers, including spot and historical prices, news cache reads and network
previews. The cached-row count totals items served during the selected window,
such as price points, stored payloads or snapshots. An item served twice counts
twice. Where the node has no observation, the summary shows **Unreported**.
The Node OS [maintenance cache](https://github.com/FortisNet/node-os/blob/main/docs/maintenance-cache.md)
has its own counters.

The same data is available at `GET /api/v1/{service}/traffic`. For example,
`/api/v1/news/traffic?minutes=15` returns three recent buckets. Use a route
ID from that response to filter further. Each registered route gets at most
864 slots (94.5 KiB), allocated on its first request. The rings of all 152
routes that the fullest configuration registers take 14 MiB; a full route
table of 192 routes is bounded to 18 MiB
([resource-budgets.md](resource-budgets.md#enforced-limits)). Each bucket retains up to eight
distinct HTTP error codes and counts additional codes under **Other**. The
total error count includes every recorded 4xx and 5xx response.

On narrow screens, **Available API** jumps to the expandable operation list.
The API dialog keeps its Close button visible while its schemas and response
scroll. Wide traffic tables scroll inside the chart panel.

## Future features

[`contracts/node-future-features.json`](../contracts/node-future-features.json) is the list of possible future features: VPN, encrypted storage, compute, agent discovery and agent agreements. These are possibilities. They are not deployed, not promised for a version and have no date. The node serves the same JSON at `/node-features.json` and renders it into the home page at build time, with its explanatory notice.

## Editing and regenerating

Edit the JSON or [`assets/node-home.html`](../assets/node-home.html), then run:

```sh
make generate-node-home generate-api-docs
make check-api-docs
```

`make check-api-docs` fails when the generated files do not match their inputs, and runs the generator's tests for schema rejection and escaping. `make test` and `make verify` run the same check.

Limits:

- The feature list has 1 to 16 entries with unique URL-safe IDs and bounded text.
- The static HTML has a byte budget. The handler renders into a 32 KiB buffer, and the generator reserves at least 4 KiB of it for the service list.
- The renderer writes into storage that the caller owns and returns zero when the page does not fit. It never sends a truncated page.

## Images and previews

`assets/` holds `node-hall.webp`, `fortisnet-lockup.svg`, `fortis-favicon.svg`, and `background.jpg`. The favicon adds a contrasting background to the FortisNet mark for dark browser chrome. The README and social previews share the 1200 × 390 pixel `assets/node-social-preview.jpg`. The executable serves that image at `/assets/social-preview.jpg`.

The assets are compiled into the program unchanged. The node serves each with its image MIME type, one-day caching, `HEAD` support and the normal security headers. Only the registered asset paths are served.

The Open Graph and Twitter tags in `assets/node-home.html` contain a fixed canonical URL and absolute image URLs. They do not depend on the request's `Host` header. An operator who serves the node under another hostname must change these URLs in `assets/node-home.html` and regenerate before building a release.

## Verification

- `operations_pages_test` exercises 128 service combinations, including exact-fit, short and null buffers, and compares the embedded assets byte for byte.
- `tests/operations_routes_test.py` checks the all-on startup and verifies that disabling Price discovery and Network catalog removes their routes while health remains available.
- `tests/operations_routes_test.py` checks the public routes on the real program: methods, query handling, security headers, JSON, asset bytes, MIME types and `HEAD`.
