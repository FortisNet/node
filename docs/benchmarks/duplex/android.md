# Flutter Android to London Node OS

13 December 2026 · Android 15 ARM64 emulator · DigitalOcean London test droplet · Linux 6.18.66-fortis x86-64

The same Flutter debug APK connected over FortisWire to two temporary gateway builds. The automatic gateway and emulator both reported the hardware features needed for accelerated AES-GCM in prior probes. The second gateway accepted only ChaCha20-Poly1305. The [gateway excerpts](gateway.txt) show the authenticated suite twice per run, once on initial admission and once after recovery. IP addresses and temporary firewall tags have been removed.

| Check | AES-128-GCM | ChaCha20-Poly1305 |
|---|---|---|
| Flutter HTTPS to example.com | Passed on manual retry with the same tunnel | Passed on first attempt |
| Independent Android app observed the expected gateway IP | 5/5 | 5/5 |
| Authenticated sessions during those five checks | 1 | 1 |
| Independent HTTPS request while gateway was paused | Timed out | Timed out |
| Original Android TUN retained through fresh handshake | Yes | Yes |
| Independent exit IP and Flutter HTTPS after recovery | Passed | Passed |
| Explicit disconnect and gateway cleanup | Passed | Passed |

The first AES HTTPS failure remains unexplained. No cipher change or manual reconnect was required. [Probe timings](android.csv) include network, TLS and web service time. A value of −1 means the TLS connection did not finish. The emulator was rate-limited to 3,072 kb/s and the runs were sequential. These observations establish connectivity and recovery only. They cannot rank cipher performance, prove leak prevention across all traffic or establish battery use on a phone.

## Procedure

The Flutter lab used full-emulator routing with a second APK under a separate Android UID. The independent probe checked VPN transport and made certificate-verified HTTPS requests to the Cloudflare trace endpoint at 1.1.1.1. It compared the observed public address with the test droplet. Each run used fresh temporary certificates. The test gateway forwarded selected DNS and public HTTPS only. Mac routing and DNS were unchanged.

Build the two [staging-only server packages](../../../vpn/point/build-cipher-lab.sh) from the node checkout. The script adds suite logging after pin verification in a temporary header and restricts the second build at compile time. No runtime cipher override was added. The client uses the normal hardware policy in both cases.

```sh
sh vpn/point/build-cipher-lab.sh /tmp/fortis-cipher-test
```

For each server use the sibling app-vpn launcher with the verified test host and either the `auto` or `chacha` directory. For this run the two sessions shared one disposable FortisLab emulator and the same installed APK. Use the Node OS staging helper for each session. Choose Connect, verify HTTPS, run `steady`, then `outage`, confirm recovery and disconnect. Stop the helper after each run. The cloud helper removes its temporary forwarding rules, NAT table, listener and credentials. Final checks found no staging directory, TUN, listener or tagged firewall rules, and both global and uplink forwarding were zero. The emulator was removed.

## Artifact identifiers

| Artifact | Revision or SHA-256 |
|---|---|
| app-vpn | `554fa94` |
| node-os staging helper | `ba99be9` |
| Debug APK | `7893f947116522c0fa64042bc7d213e4c04a9b709c1bcdf7044725e7b8e6befa` |
| Automatic gateway | `aaeecd1a1af9881d1c123ce6f9d5df02e6c31049ea3273c5e1d5b193f6d83916` |
| ChaCha-only gateway | `030a8189baa0a80b06aa4f0df7ea0ac7f3ab5a06c6b6a37de1a179580eaebc47` |

The [duplex scheduling experiment](README.md) covers the supervised worker. This Flutter test exercises the single-packet internet-exit implementation.
