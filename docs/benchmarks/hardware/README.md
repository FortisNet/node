# Hardware-aware DTLS validation

13 December 2026 · Linux ARM64 Docker VM on Apple M3 Max · OpenSSL 3.5.10

**Status.** Both cipher paths passed local correctness tests. Neither full performance run met the existing 1% mixed-traffic budget in every case. These results do not qualify a production deployment.

## Which suite did each endpoint use?

The [hardware policy](../../FortisWire.md#cipher-selection) is evaluated before handshake. The [transport tests](../../../vpn/tests/transport.cpp) inject the feature combinations and then perform real mutually authenticated DTLS handshakes. They check the negotiated name on both peers and exchange maximum-size codec records in both directions. The worker's inner IP MTU stays at 1,420 bytes.

| Check | Observed result |
|---|---|
| Four hardware pairs × supervised, point, pool and exit | All 16 passed. Only accelerated pairs selected AES-128-GCM. |
| Missing AES, missing polynomial multiply, missing feature information | ChaCha-only policy in each case |
| Disallowed AES-256 peer or AES-only peer facing a ChaCha-only endpoint | Setup rejected |
| Same identity attempting to renew under another suite | Association match rejected |
| Segmentation, receive aggregation, loss and unsupported offload | Passed for both suites |
| ChaCha-only client with dual-suite Linux gateway | Private DNS, 256 KiB bidirectional TCP, wrong pin rejection, two independent clients, reconnect and teardown passed |
| Two ChaCha-only workers | Backpressure, dropped controls and blackout expiry passed |
| Apple silicon | Both sysctls reported 1. The native pair selected AES-128-GCM and all 16 policy cases and five macOS agent tests passed. |
| ARM64 Linux | Both hardware flags present. The native DTLS pair selected AES-128-GCM. |
| Emulated x86-64 | Probe reported AES-NI and PCLMULQDQ. This verifies the probe under emulation only. |
| Android ARM64 | Debug JNI library compiled. No physical phone test in this run. |

The Linux integration test used a temporary client build pinned to ChaCha and the unchanged dual-suite gateway. This exercises the real packet path without requiring a second CPU. The test-only header substitution follows the [fixed-cipher runner](../../../vpn/point/run-memory.sh). No production override or hardware spoofing flag is exposed. The [sanitizer tests](../../../vpn/lab.sh) also passed. A real low-power device, battery measurements and sustained cross-host tests remain open.

## Fixed-cipher point check

The [worker harness](../../../vpn/point/run-memory.sh) temporarily pins one cipher per build to isolate the cost of each suite. It measures combined user and system CPU for both workers, including authentication and 10,200 bidirectional packet pairs. Six trials alternate order. With [normal acceleration](point/native.csv) AES used 273.38 ms versus 284.94 ms for ChaCha. With [OpenSSL restricted to NEON](point/neon.csv), ChaCha used 286.18 ms versus 390.87 ms for AES, a **26.8% saving**. An OpenSSL mask affects the library only. It does not simulate missing OS flags for automatic policy selection.

Reproduce the medians with `python3 -B vpn/point/memory_report.py docs/benchmarks/hardware/point`. The [memory control](point/memory.csv) retains the previous single-packet framing comparison.

## Supervised worker throughput check

Both peers had hardware acceleration and used AES. Each 72-observation run compares automatic processing against batch-only mode using the **same** [worker binary](worker.sha256). The percentages measure packet processing mode differences, not a comparison against the previous build or between ciphers. The first run overlapped other local validation. The repeat used an otherwise idle VM.

| Run | One queue mixed | One queue duplex | Two queues mixed | Two queues duplex |
|---|---:|---:|---:|---:|
| [First medians](paired.md) | +0.8% | **−1.23%** | +4.7% | −0.9% |
| [Repeat medians](repeat.md) | +0.2% | −0.7% | +1.6% | **−1.04%** |

The [guard](../../../vpn/bench/guard_mixed.py) uses unrounded median wall times. The rounded −1.0% in the repeat report exceeds the limit at full precision. Preserve both runs for the next comparison.

[First CSV](paired.csv) · [First counters](paired-counters.txt) · [Repeat CSV](repeat.csv) · [Repeat counters](repeat-counters.txt)

## Reproduction

Use the [lab prerequisites](../../../vpn/README.md) and a fresh output directory. Run the guard separately on each result. An exit code of one means at least one workload missed the budget.

```sh
sh vpn/lab.sh test
sh vpn/lab.sh asan
sh vpn/build-fortiswire.sh build/hardware
FW_BATCH_TEST=auto sh vpn/tests/fortiswire.sh build/hardware
FW_QUEUE_RUN=adaptive sh vpn/tests/fortiswire.sh build/hardware > fresh.csv 2> fresh.log
python3 -B vpn/bench/segment_report.py fresh.csv
python3 -B vpn/bench/guard_mixed.py fresh.csv
```
