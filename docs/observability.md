# Node host and VPN charts

From the main dashboard choose **Host** or **VPN**. Direct routes are `/dashboard/host` and `/dashboard/vpn`. Both require the metrics bearer token. The host view works without a VPN. The VPN view includes the host charts so a traffic spike can be compared with CPU pressure in the same interval. It hides session panels when there are no enabled readings in view. A disabled flag is intentional. A missing report is unknown.

Choose a sampling interval, then use Older or Newer to move one page. Two adjacent pages are loaded for continuity. The current view refreshes every ten seconds when visible and the chart does not have focus. Use Pause to freeze updates. Point at a chart or focus it and press the left and right arrow keys for exact UTC readings. A dash indicates missing data. A gap can occur during startup, reboot, a failed collection or an unavailable counter. If a fetch fails, treat any remaining curves as historical.

## Operator access

Configure a strong, unique `METRICS_TOKEN` using the supported protected Node environment and restart the Node process in a maintenance window. The host and VPN pages and their data require the same authorization. An absent or incorrect credential returns 401. The public dashboard alone does not log you in. Avoid tokens in query strings, screenshots, source control, browser storage and shell history.

For a browser on a trusted single-user workstation, use the separate [Caddy configuration](observations.caddy). Set NODE_HOST to the trusted DNS name without a scheme or path. Supply the matching METRICS_TOKEN through a protected process environment. Run `caddy hash-password` interactively and set OPERATOR_PASSWORD_HASH to its output. Keep the plaintext password in a password manager. From this repository run `caddy run --config docs/observations.caddy --adapter caddyfile`. Open http://localhost:9191/dashboard/vpn and sign in as operator. The proxy checks the password and attaches the bearer token upstream over HTTPS. The browser fetches charts through the same proxy. Stop the proxy when finished. Keep the listener and Caddy admin interface private. Never add this proxy to the public site.

## Operator API

```sh
curl -fsS --header @"$PRIVATE_HEADER_FILE" "$NODE/observations.json?step=300&page=0" |
  jq '.points[] | {utc: (.[0]|todate), cpu:.[1], steal:.[2], tunnels:.[29], paid:.[44], free:.[45], samples:.[51]}'
```

Use an owner-readable file containing the single Authorization header with the Bearer scheme and token. Use the HTTPS node origin for NODE. The response has version 1, step in seconds, an absolute generation and a points array. Defaults are step 5 and page 0. Valid steps and maximum page ages are 5/12, 60/48, 300/72, 3600/6 and 86400/1. Page age zero is the current generation. Subtract page age from floor(current Unix time / (width × step)) to determine the requested generation. Width is 60 for minute pages and 120 otherwise. Invalid ranges return HTTP 400. Missing or overwritten pages return HTTP 200 with an empty array. At a boundary, page zero can be empty while page one contains the latest data. Fetch both and check consecutive generations before merging. Deduplicate by timestamp across retries. The API filters future rows and rows starting more than 30 days ago even if the recorder has stopped. The oldest page can be partially filled. A continuous 30-day run produces up to 8,640 five-minute points. Shorter tiers wrap sooner. HEAD returns headers only.

### Point columns

All indices are zero based. Values are integers or null. Never coerce null to zero. Read known positions and tolerate appended columns. The current producer has 120 positions. Older pages may stop after 59. The viewer also accepts the earlier 52-position development fixture.

| Index | Reading in index order | Reduction within an interval |
|---|---|---|
| 0 | Interval start in Unix seconds | UTC aligned |
| 1–3 | Host CPU busy, steal, I/O wait in percent | Mean |
| 4–6 | Memory used %, available MiB, used swap MiB | Mean |
| 7–10 | RX and TX kbps, RX and TX packets per second | Mean |
| 11–14 | RX and TX errors, RX and TX drops | Sum of deltas |
| 15–19 | TCP retransmissions, failed opens, established resets, listen drops, listen overflows | Sum of deltas |
| 20–26 | UDP input datagrams, output datagrams, input errors, no listener, receive buffer errors, send buffer errors, checksum errors | Sum of deltas |
| 27 | Out-of-memory kills | Sum of deltas |
| 28 | VPN enabled, 1 or 0 | Last known |
| 29–31 | Connected tunnels, monitor RTT in ms, missed packets per three-packet burst | Rounded means |
| 32–33 | Admission limit and drain flag | Last known |
| 34–36 | Host CPU %, steal %, connected tunnels | Maximum |
| 37–38 | TCP received and sent segments | Sum of deltas |
| 39–42 | Established sockets, context switches, runnable processes, total RAM in MiB | Means except context switches, which are summed |
| 43 | Exit ready flag | Last known |
| 44–48 | Paid, free, dedicated, unclassified and pending handshakes | Mean per gauge |
| 49–51 | Distinct monitor bursts, missed probes and host samples | Totals |
| 52–53 | Busiest logical CPU %, gateway worker CPU % of one core | Means |
| 54–58 | Opened, replaced, retired, adapter activation failures and session I/O failures | Sum of deltas |
| 59–61 | CPU busy, steal and softirq | Basis points, divide by 100 for percent |
| 62–64 | CPU, memory and I/O pressure | Linux some avg10 in basis points |
| 65–69 | Conntrack used and limit, file handles and maximum, socket pages | Resource gauges |
| 70–72 | TCP timeouts, network backlog drops and budget exhaustion | Event totals |
| 73–76 | Tunnel RX and TX bytes, then RX and TX packets | Inner totals without monitor |
| 77–82 | RX and TX kbps, RX and TX packets/s, busiest core and memory % | Peaks of sampled values |
| 83–87 | Minimum limit, seconds ready, draining, known and missing | Minimum then durations |
| 88–90 | Counter resets, write errors and recorder starts | Counts |
| 91–97 | Monitor RTT bins through 10, 25, 50, 100, 250 and 500 ms, then jitter | Bin counts and successive difference in ms |
| 98–101 | Free disk MiB, disk read and write ms, uptime seconds | Space, accumulated times and uptime |
| 102–108 | Worker peak KiB, failed handshakes, handshake ms, sample cost µs, absolute clock offset µs, worker and publisher age seconds | Worker and recorder diagnostics |
| 109–113 | Rejected inbound, rejected outbound, oversized, authorization loss and peer close | Event totals |
| 114–119 | Successful handshake bins through 50, 100, 250, 500, 1000 ms and above | Counts |

### Worked examples

- Two bursts with one unanswered packet give 100 × column 50 / (3 × column 49) = 16.67%. A missing denominator means unknown. Do not use rounded column 31 for combined loss. A timeout is absent from the RTT average.
- A 60-second chart with columns 34 and 1 equal to 94 and 32 shows a brief high reading. A 90% busiest core on a mostly idle host suggests checking a single worker. Host CPU, Node process CPU and gateway worker CPU have different denominators.
- If RX drops rise with UDP receive errors, inspect buffers and host contention. UDP error types overlap. There is no evidence identifying the application that lost a datagram.
- Five paid associations, four free and one pending need not equal the tunnel counter. Pending handshakes can replace existing associations. Monitor and worker sample times differ. Two gateways can carry associations for the same person. Window averages round independently. Use the authenticated account console for reservations.
- At 10:05 a five-minute row with 12 samples contains about one minute of readings. Treat its event totals as incomplete. Do not extrapolate missing time. A restart restores the latest usable checkpoint and can lose the remaining partial minute.

The HTTP process selects an allowlisted file from the read-only release status mount. It never opens the gateway registry. Root-owned reports are trusted inputs. No client addresses, certificate identifiers, destinations or payloads are returned. Keep responses private. A single tunnel can be visible at this resolution.

Run `python3 -B tests/observations_routes_test.py build/fortis_node` after building. Set `OBS_BROWSER=1` with Chrome and Playwright available for keyboard, mobile, desktop and enabled/disabled checks. An optional second argument is an offline directory of recent Node OS pages. See [signed registration](../service-registration/README.md) for the smaller fleet export.

## Recorder health

Expand **Recorder health** on either private dashboard. The same bearer protects `/observations.json?health=1`. The fixed, read-only runtime file is limited to 2 KiB. Version 0 means no report is available, as during an upgrade. Version 1 is a process snapshot refreshed roughly once a minute. The dashboard warns when the report differs from browser time by more than two minutes. Verify both clocks before investigating a gap.

For example, 98 samples and two missed ticks show 98% coverage. This describes sampling since process start, including any gap carried from the previous checkpoint. A pending count of three just after midnight means three tiers have a closed row awaiting storage. If the next snapshot shows zero pending, three successful retries and zero discarded, those writes recovered. A discarded row requires a gap investigation. Approximate page write volume extrapolates successful persistent page commits since startup. It excludes checkpoints, trimming, incident files, the journal and physical write amplification. The size gauge counts logical page, capture and checkpoint bytes. It includes volatile pages. The oldest and newest times describe five-minute history alone.

If time is unstable the recorder suspends history changes. Check the host clock and NTP before trusting the age of the newest row. Never copy these diagnostics onto the public network site.

## Reading the clock status

With a steady clock and a previously synchronized baseline in this boot, **Recording using elapsed time** means signed intervals continue and the recorder defers destructive retention. **Uncertain clock** means the recorder cannot assign safe UTC timestamps. It isolates host readings in a temporary one-day ring. The isolated sample counter counts ticks since process start, including ticks whose history has since rotated. They do not enter signed or public data. Expiry can remain paused for a day after time has recovered.

After an interruption, retry, discard, failure and correction counters can include restored values. Coverage is local to the recording process. On a six-minute service restart expect gaps in the underlying samples. A current signed interval can resume at the next full five-minute boundary. Never reset a clock merely to clear an alert.
