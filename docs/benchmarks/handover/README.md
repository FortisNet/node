# Shared gateway and handover evidence

14 December 2026 · Docker Desktop, Linux ARM64 · development fixtures

## Supervised worker regression check

The supplied-key credential path changed the compiled [supervised executable](worker.sha256). Each trial compares the same executable's automatic and batch-only modes. These are separate from Android and shared gateway packets. There are three trials per configuration with the middle trial reversing order. Percentages are automatic throughput relative to the batch-only median. The guard allows a loss of at most 1% for each of the four cases.

| Conditions | One queue mixed | One queue duplex | Two queues mixed | Two queues duplex | Guard |
|---|---:|---:|---:|---:|---|
| [Emulator active](paired.md) | −0.0% | +5.8% | +3.0% | +3.5% | Pass |
| [Emulator active, repeat](repeat.md) | −2.3% | +1.9% | +2.3% | −10.1% | Fail |
| [Emulator closed](isolated.md) | +1.2% | +5.2% | −0.9% | +3.3% | Pass |
| [Emulator closed, repeat](isolated-repeat.md) | +2.4% | +10.0% | +3.8% | +5.4% | Pass |

The first two runs coincided with an Android emulator and gateway on the same host. The next two ran after both were stopped. This comparison cannot isolate the cause of variation. The two isolated runs supply the reproducible local gate. The loaded failure remains a release risk. Reproduce using the [paired runner](../point/README.md). Run the guard on both captures. The adjacent CSV files contain all 288 raw measurements.

## Connectivity

A Linux TCP echo stream retained the original client adapter and verified random bytes before, during and after replacing two associations. A wrong leaf signed by the same CA failed admission. Another reserved device was active. An IPv6 UDP datagram with a 1,372-byte payload and a 128 KiB TCP echo crossed an isolated gateway with forward and return counters. Public DNS and HTTPS were checked separately over IPv4.

Two planned 210-second refreshes were observed on the Android 15 ARM64 emulator using AES-128-GCM. Independent HTTPS probes succeeded on each side of renewal, with unchanged client and gateway interface indices during each transition. These probes used different TCP connections. The uninterrupted stream test ran on Linux. The Android encrypted import was tested separately. A damaged envelope prevented admission and the independent app timed out. Restoring the original envelope allowed another connection. On the final debug build, an independent HTTPS request succeeded, timed out during gateway suspension and succeeded again after restoration. The emulator retained tun0 at index 18 throughout. The local gateway and host share a public address, so a matching address alone cannot prove tunnel use.

No live cloud deployment, physical-phone measurements, multi-day run or WireGuard comparison is implied.

## Memory with two authenticated devices

The [pool samples](pool.csv) cover the complete Linux fortiswired process tree. Each launch established two pinned client sessions with independent private DNS traffic. Five readings of proportional set size (PSS) were taken at half-second intervals. The launch order was dedicated, shared, shared, dedicated. Clients, DNS fixtures and kernel memory are excluded. The two dedicated launch medians were 7,562 and 7,412 KiB across five processes. The shared medians were 7,066 and 7,251 KiB across two processes. The midpoint of those medians fell from 7,487 to 7,158.5 KiB (4.4%). This small sample does not establish memory per user or maximum capacity.

Reproduce from Node with the Linux ARM64 package built by `sh vpn/build-fortiswire.sh`. Each mode has a separate network and credentials. The sampling path checks both devices again after collection and exits before the longer fault tests.

```sh
for mode in no yes yes no; do
  FW_POOL_TEST=1 FW_SAMPLE_POOL=1 FW_SHARED_GATEWAY="$mode" sh vpn/point/linux-test.sh "$PACKAGE/fortis-link"
done
```
