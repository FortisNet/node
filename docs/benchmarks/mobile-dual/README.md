# Android continuity and gateway admission, 14 December 2026

## What the tests establish

The ARM64 Android 15 emulator used the Flutter debug client, its own P-256 signing key and a local Node OS test container. The second run used the static ARM64 fortiswired binary with SHA-256 `115af54ae2013db2ccf4f913b8977b13d3ac1f411c2aa7e34b91e68274cfa27c`. The emulator had a 3,072 kbit/s cap in each direction. The gateway forwarded IPv4 internet traffic and routed IPv6 to a controlled backend on a second internal bridge. The gateway and client negotiated exit/2 with AES-128-GCM. The independent Android application used a separate UID. No host-wide VPN route was installed.

The first run exchanged one full-size IPv6 UDP payload followed by **919 verified TCP echoes over 235 seconds**. The longest measured echo took 43 ms. Each echo used 1,372 fresh random bytes. The backend accepted one TCP connection and the gateway recorded two authenticated associations. Android tun0 stayed at index 18 and server fwpoint0 at index 11. The app verified HTTPS again after the change. A later attempt to automate interface checks stopped before probing because Android denied the link query. The helper now uses the address query that worked in the first run.

With asynchronous gateway admission enabled, a fresh emulator passed the automated Node OS check (`tools/fortiswire/check-mobile-v6.sh`) with **922 TCP echoes in 235 seconds** and a maximum observed echo time of 62 ms. The probe reported 781 confirmed exchanges when the helper observed the new association. Interface indices stayed at 18 and 11 and only one backend TCP connection was accepted. Forward and return counters reached 3,706 and 1,879 packets. The first run used the earlier synchronous gateway. The difference between two maxima cannot establish the effect of the code change.

After the stream finished, suspension caused a separate IPv6 UDP probe to time out at five seconds. On restoration, the public IPv4 TCP 80 check, HTTPS, IPv6 UDP and a fresh IPv6 TCP echo succeeded. Android kept tun0 at 18. The gateway recreated its revoked interface at index 12. The short recovery probe was stopped after confirming the new connection.

This endpoint is simulated. TCP retransmission can hide loss. These checks do not verify open-internet IPv6, arbitrary destinations, UDP continuity across renewal, cellular roaming, physical phones or battery drain.

## Shared gateway

The [32-slot test](../../../vpn/point/README.md#exercising-all-reserved-slots) accepted 32 distinct pinned clients simultaneously. It delivered 512 verified DNS responses across 16 rounds and released all 32 server interfaces. Clients used 32 packet socket pairs in one isolated namespace. The server used real TUN interfaces. This checks the reservation limit with low traffic.

The daemon test stopped only the privileged adapter broker. A second client requesting a fresh adapter timed out. The first client continued DNS exchanges. After the broker resumed, the worker discarded the late descriptor, then admitted the second client successfully. The same test also exercised a rejected candidate and two accepted handovers on an original Linux TCP stream. Run `sh vpn/qualify.sh` in Node to include this case. The two throughput gates use recorded supervised-worker samples. There was no new throughput comparison.

A separate run against the static Linux ARM64 gateway used two pinned clients. One sent repeated DNS queries. The other completed 32 authenticated connections with a new client interface each time, alternating explicit disconnect and application exit. The parent and worker retained their process IDs and returned to four and eight open descriptors respectively. See the [reconnect test](../../../vpn/point/README.md#repeated-admission-on-the-shared-daemon). This does not establish multi-user capacity.

The separate [in-process fixture](../../../vpn/bench/churn.cpp) created 512 sessions per run, idled for one minute, forced partial descriptor allocation failure, then replaced each session 16 times. All three runs returned from 1,027 live descriptors to three. The [raw samples](churn.csv) report peak RSS for both sides in one process. They cannot establish the memory cost of a production gateway. Reproduce with `sh vpn/lab.sh churn`.

## Resource samples

These samples were taken during the second stream test under light echo traffic. The VPN app was in the background while the probe was visible. Several other builds ran on the host. The intervals are separate and neither is an idle baseline.

- The [Android process](android.csv) used 11 CPU ticks at 100 Hz over 30.026 seconds, approximately 0.37% of one core. Six RSS readings ranged from 89.3 to 93.9 MiB. Android reported substantial swap PSS. Do not add those numbers to RSS or extrapolate to a release build. Use `python3 -B tool/sample-android.py` in the Flutter checkout.
- The [gateway cgroup](gateway.csv) used 18,436 microseconds of CPU over ten seconds, approximately 0.18% of one core. Memory readings were 9,560,064 and 9,641,984 bytes. Drop and error counters on the TUN stayed at zero. This includes helpers and the container's other work. Enter `sample` in the local launcher to capture two readings.

For the Android test, run `FW_PUBLIC_TRANSPORT=yes FW_DUAL_STACK=yes sh tool/fortiswire-android.sh --local` in Flutter. Connect in FortisLab and enter `stream6` in the launcher. Keep the emulator alive through the scheduled renewal.
