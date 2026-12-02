# FortisNet Node API paths

FortisWallet and other clients use `/api/v1/{service-id}/{resource}` for
service operations. Use lower-case, hyphen-separated path segments and
plural names for collections, such as `conversations`, `addresses` and
`transactions`. Put the resource ID after its collection. For example,
`POST /api/v1/ai/conversations/{id}/messages` adds a message to one
conversation. Use query parameters for filters, pagination and identifiers
accepted in batches. URL-encode individual IDs that go in path segments.

The version is the first segment after `/api`. Add backwards-compatible
operations or fields to `v1`. Introduce a new major path, for example
`/api/v2`, for breaking changes. Publish supported versions through
`GET /api`. The short service ID stays the same across the node, CLI,
service directory and browser URL.

## Discover a node's services

| Request | Response |
| --- | --- |
| `GET /api` | Supported API versions and their directories. |
| `GET /api/v1` | All nine service entries with `id`, `name`, `enabled`, `page` and `api`. |
| `GET /api/v1/{service-id}` | One service entry with an `operations` array of method and path templates registered by this node. |
| `GET /{service-id}` | A human-readable, node-served page for the same service. |
| `GET /node-services.json` | The service entries Node OS uses for its status reports and dashboard links. |

Discovery and the service pages are public. All nine services start on by
default. If an operator turns a service off, its entry and browser page
remain available, the entry reports `enabled: false`, and its operations
return 404 on both the canonical and legacy paths. An enabled service lists
the operations registered by that build and configuration. Calling an
operation still depends on its authentication, quota and provider rules.
Each service page explains what the service does and links to its
section of the generated API reference at `/docs#service-{service-id}`.
The reference lists the interfaces a node can expose. Its machine-readable
contract is available at `/openapi.yaml`.

## Try an API request in the browser

On a service page such as `/networks` or `/prices`, open an operation in
**Available API** on the right. On a narrow screen the list stacks above
the service content. Expand the request parameters, request body (if
applicable), or responses to read the contract. Referenced OpenAPI
components are available in the same dialog. The list uses the node's
live service directory, so a disabled service displays its status
instead of offering unavailable routes.

In `/docs`, use **Try request** on a public read. For example, choose
**Read the public network preview catalog** on `/networks`, then click
**Send request**. The dialog shows the HTTP status and response body.
To inspect one network's cached snapshot, use the other preview operation
and enter a catalog ID such as `eth-mainnet`.

The runner sends only same-origin, public `GET` and `HEAD` requests
with supported parameters. It omits credentials, rejects redirects, and
limits the response preview to 128 KiB. Protected operations still show
their schemas. Use a native client with the required credentials for
protected reads and operations that change data.

## Service directory

The paths in the last column are relative to the service's API index.
HTTP methods, parameters and response formats are in the OpenAPI reference.

| Service | ID | API index | Browser page | API reference | Operation paths |
| --- | --- | --- | --- | --- | --- |
| Price discovery | `prices` | `/api/v1/prices` | `/prices` | `/docs#service-prices` | `/spot`, `/history`, `/candles`, `/snapshot`, `/markets`, `/tokens/compare`, `/bittensor/analytics`, `/networks/{network}/tokens/search`, `/networks/{network}/tokens/{tokenId}` and its `/page`, `/holders/history`, `/liquidity/history`, `/liquidity/pools` and `/liquidity/summary` |
| News & media | `news` | `/api/v1/news` | `/news` | `/docs#service-news` | `/articles`, `/articles/{id}`, `/articles/{id}/reactions`, `/media/{key}` |
| AI models | `ai` | `/api/v1/ai` | `/ai` | `/docs#service-ai` | `/conversations`, `/conversations/{id}/messages`, `/conversations/{id}/messages/{messageId}/retry` |
| Network catalog | `networks` | `/api/v1/networks` | `/networks` | `/docs#service-networks` | `/catalog` |
| Wallet & chain data | `wallet` | `/api/v1/wallet` | `/wallet` | `/docs#service-wallet` | `/sync`, `/networks/{network}/overview`, `/networks/{network}/addresses/{address}/{facet}` for `balances`, `insight`, `nfts`, `token-holdings` and `transfers`, plus `/networks/{network}/transactions/{hash}` and its `/view` |
| Cross-chain quotes | `cross-chain` | `/api/v1/cross-chain` | `/cross-chain` | `/docs#service-cross-chain` | `/providers`, `/quotes`, `/status` |
| Tokenized stocks | `stocks` | `/api/v1/stocks` | `/stocks` | `/docs#service-stocks` | `/networks/robinhood/tokens`, `/networks/robinhood/tokens/{address}`, `/networks/robinhood/sponsored-trades/{action}` for `capabilities`, `prepare` and `submit`, plus `/networks/robinhood/transactions/diagnose` |
| Dash payments | `dash-payments` | `/api/v1/dash-payments` | `/dash-payments` | `/docs#service-dash-payments` | `/names/resolve` |
| Sandboxes | `sandbox` | `/api/v1/sandbox` | `/sandbox` | `/docs#service-sandbox` | `/sandboxes`, `/sandboxes/{sandbox}`, `/sandboxes/{sandbox}/applications/{app}`. A sandbox's page and its applications are at `/sandbox/{sandbox}` and below, outside the API prefix ([sandbox-control.md](sandbox-control.md#the-sandbox-service)) |

The core device routes are `POST /api/v1/devices` and the `/challenge`,
`/rotate` and `/revoke` operations. Crash reports and missing-price identifier
reports use `POST /api/v1/operations/crash-reports` and
`POST /api/v1/operations/missing-price-identifiers`. These routes are outside
the nine service switches. Health and metrics retain `/healthz` and
`/metrics`.

On a configured Linux Node OS host, `POST /api/v1/wireguard/peers` lets
an authorized device claim a lease for its public key. The node applies
enrollment policy. Node OS manages the tunnel, stored leases, and traffic
limits. [WireGuard enrollment and lease lifecycle](native-runtime.md#optional-wireguard-enrollment)

The [base OpenAPI contract](../contracts/openapi.base.yaml),
[native OpenAPI contract](../openapi.native.yaml), and
[protobuf schemas](../proto/schema/) describe the available interfaces.

## Compatibility and local checks

The older `/v1/…` paths remain direct aliases with the same methods,
handlers, device authorization, quotas, query parameters and payloads.
The [route map](../contracts/api_v1_routes.def) is shared by the runtime
and OpenAPI generator. Add the canonical path for a legacy handler there,
update the OpenAPI contract and run `make generate-api-docs check-api-docs`.

Use the address of your local node. The commands below assume the
standalone port from the README. For a managed Docker instance, use the
HTTPS address and port from the [manual Docker test](manual-docker-test.md).

```sh
NODE_URL=http://127.0.0.1:8080
curl --fail --silent --show-error "$NODE_URL/api" | python3 -m json.tool
curl --fail --silent --show-error "$NODE_URL/api/v1" | python3 -m json.tool
curl --fail --silent --show-error "$NODE_URL/api/v1/ai" | python3 -m json.tool
curl --fail --silent --show-error "$NODE_URL/ai"
```

Open the `/ai` URL in a browser to see the model page, and follow its API
documentation link to `/docs#service-ai`. On Node OS,
`fortis service off ai` applies a restart. Repeat the requests to see the
disabled page and empty operation list. Use `fortis service on ai` to
restore it. For a standalone process, restart it with
`--disable-service ai` before the port argument.
