# Configure FortisNet Node

The node reads its environment at startup and keeps the configuration in
memory for the life of the process. On Node OS, `fortis env set` and
`fortis env unset` restart a running node when an override changes.
A stopped node applies the change at its next start.
[Node OS environment management](https://github.com/FortisNet/node-os/blob/main/docs/operating.md#node-environment-settings)

The startup defaults are in
[src/config/native_config.h](../src/config/native_config.h), and
[src/config/native_config.cpp](../src/config/native_config.cpp) validates
overrides. The architecture guide links to the code for
[request and router limits](architecture.md#42-admission-and-dispatch).
Configure and test the Ethereum balance pilot with the
[provider evidence operator guide](provider-evidence-plan.md#operator-setup).

| Setting | Purpose |
| --- | --- |
| `FORTIS_KV_DIR` | Directory of the persistent store |
| `FORTIS_NODE_COUNTRY_CODE` | Optional ISO 3166-1 alpha-2 code for this deployment. `GET /healthz` reports it in uppercase as `countryCode`. Unset, empty, or invalid values leave the field absent. |
| `NODE_ENV`, `ATTESTATION_MODE` | Deployment mode and the device attestation policy |
| `FORTIS_ANDROID_ATTESTATION_REQUIRED`, `FORTIS_APPLE_ATTESTATION_REQUIRED`, `FORTIS_DESKTOP_ATTESTATION_REQUIRED` | Set verification requirements per platform. Review these alongside `NODE_ENV` and `ATTESTATION_MODE` |
| `FORTIS_NATIVE_PRICE_ROUTE_CANARY` | Set `0` to disable price discovery |
| `FORTIS_PRICE_SNAPSHOT_ENABLED` | Set `0` to disable the shared price snapshot for default wallets. It is on whenever price discovery is |
| `FORTIS_PRICE_WARM_COINS` | Select the scheduled USD warm list. Use comma-separated CoinGecko IDs or an empty value to turn off scheduled coin warming. |
| `FORTIS_SPLIT_PRICE_STORE=1` | Keep prices in a store of their own |
| `FORTIS_CA_BUNDLE_PATH` | Trusted certificate authorities for upstream calls |
| `FORTIS_COINGECKO_API_KEY_FILE`, `COINGECKO_TIER` | Price provider credential file and tier |
| `FORTIS_ETHEREUM_RPC_PROFILE_FILE` | Ordered HTTPS providers for Ethereum mainnet balance reads |
| `FORTIS_ETHEREUM_CHECKPOINT_FILE` | Independently validated finalized header for native ETH proof requests |
| `FORTIS_NATIVE_AI_CANARY` | Set `0` to disable AI models and conversation routes |
| `FORTIS_SANDBOX_SOCKET`, `FORTIS_SANDBOX_SPOOL`, `FORTIS_SANDBOX_GRANT_TOKEN` | Connect to the host broker and control who can provision a sandbox. See [sandbox setup and service controls](sandbox-control.md#the-sandbox-service) |

## Enable or disable services

For a standalone node, add `--disable-service ID` before the port in the
startup command. For example, `./build/fortis_node --disable-service ai 8080`
starts the node with AI off. On Node OS, run `fortis service off ai` or
`fortis service on ai`. Node OS saves the setting, restarts a running node
if needed, and publishes the node's report in `/node.json`. Disabled routes
return 404. [Service IDs, settings, and routes](node-home.md#service-list)

Node OS passes its saved preferences as service IDs when it starts the
node. Node owns the service names, available routes, and defaults. Managed
preferences override legacy service environment values. Explicit
`--enable-service` and `--disable-service` arguments take precedence.

## Check a running node

Use `/healthz` for process health, `/statusz` for a summary and `/errors`
for public failures. On Node OS, `/firewall` shows masked request volumes,
audit drops, early refusals, and host connection counters. Host administrators
can use `fortis firewall` to inspect recent requests by source IP. [Firewall guide](https://github.com/FortisNet/node-os/blob/main/docs/firewall.md)

Provider key files, device credentials, and backups that contain them
need private storage. Keep them out of source control.
