# Node host and VPN charts

From the main dashboard choose **Host** or **VPN**. Direct routes are `/dashboard/host` and `/dashboard/vpn`. Both are public. The host view works without a VPN. The VPN view includes the host charts so a traffic spike can be compared with CPU pressure in the same interval. It hides session panels when there are no enabled readings in view. A disabled flag is intentional. A missing report is unknown.

Choose a sampling interval, then use Older or Newer to move one page. Two adjacent pages are loaded for continuity. The current view refreshes every ten seconds when visible and the chart does not have focus. Use Pause to freeze updates. Point at a chart or focus it and press the left and right arrow keys for exact UTC readings. A dash indicates missing data. A gap can occur during startup, reboot, a failed collection or an unavailable counter. If a fetch fails, treat any remaining curves as historical.

## Public API

```sh
curl -fsS "$NODE/observations.json?step=300&page=0" |
  jq '.points[] | {utc: (.[0]|todate), cpu:.[1], steal:.[2], tunnels:.[29], paid:.[44], free:.[45], samples:.[51]}'
```

The response has version 1, step in seconds, an absolute generation and a points array. Defaults are step 5 and page 0. Valid steps and maximum page ages are 5/12, 60/24, 300/216, 3600/146 and 86400/365. Page age zero is the current generation. Subtract page age from floor(current Unix time / (120 × step)) to determine the requested generation. A page holds up to 120 closed intervals. Invalid ranges return HTTP 400. Missing or overwritten pages return HTTP 200 with an empty array. At a boundary, page zero can be empty while page one contains the latest data. Fetch both and check consecutive generations before merging. Deduplicate by timestamp across retries. HEAD returns headers only.

### Point columns

All indices are zero based. Values are integers or null. Never coerce null to zero. Read known positions and tolerate appended columns. The initial producer has 59 positions. The viewer also accepts the earlier 52-position development fixture.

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

### Worked examples

- Two bursts with one unanswered packet give 100 × column 50 / (3 × column 49) = 16.67%. A missing denominator means unknown. Do not use rounded column 31 for combined loss. A timeout is absent from the RTT average.
- A 60-second chart with columns 34 and 1 equal to 94 and 32 shows a brief high reading. A 90% busiest core on a mostly idle host suggests checking a single worker. Host CPU, Node process CPU and gateway worker CPU have different denominators.
- If RX drops rise with UDP receive errors, inspect buffers and host contention. UDP error types overlap. There is no evidence identifying the application that lost a datagram.
- Five paid associations, four free and one pending need not equal the tunnel counter. Pending handshakes can replace existing associations. Monitor and worker sample times differ. Two gateways can carry associations for the same person. Window averages round independently. Use the authenticated account console for reservations.
- At 10:05 a five-minute row with 12 samples contains about one minute of readings. Treat its event totals as incomplete. Do not extrapolate missing time. A supervisor restart loses unfinished intervals.

The HTTP process selects an allowlisted file from the read-only release status mount. It never opens the gateway registry. Root-owned reports are trusted inputs. No client addresses, certificate identifiers, destinations or payloads are returned. Anyone who can reach the routes can see aggregate activity, including sparse intervals.

Run `python3 -B tests/observations_routes_test.py build/fortis_node` after building. Set `OBS_BROWSER=1` with Chrome and Playwright available for keyboard, mobile, desktop and enabled/disabled checks. An optional second argument is an offline directory of recent Node OS pages. See [signed registration](../service-registration/README.md) for the smaller fleet export.
