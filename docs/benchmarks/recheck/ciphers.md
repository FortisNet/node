# Can a different cipher double FortisWire throughput?

**Keep AES-128-GCM on both tested machines.** It won at every tested record size with normal CPU features. ChaCha20-Poly1305 is worth testing on devices without fast AES and polynomial multiplication. Switching the entire fleet would slow down the two machines measured here.

[VPN comparison](README.md) · [All sizes and ratios](cipher-summary.csv) · [Benchmark source](../../../vpn/bench/crypto.cpp) · [Suite definitions](../../../vpn/include/cipher_policy.hpp)

## What the hardware changes

13 December 2026 · OpenSSL 3.5.10 · median mixed payload Gb/s for encryption and verified decryption together. Each row links to its 126 raw observations. Higher is better.

| Machine and OpenSSL features | AES-128-GCM | AES-256-GCM | ChaCha20-Poly1305 | Fastest versus next best |
|---|---:|---:|---:|---|
| [London Node OS, normal](x86.csv) | **4.092** | 2.978 | 1.786 | AES-128, 1.37× |
| [M3 Max Linux VM, normal](arm.csv) | **9.099** | 8.780 | 3.476 | AES-128, 1.04× |
| [London, AES-NI and PCLMULQDQ masked](x86-noaes.csv) | 0.677 | 0.599 | **1.819** | ChaCha, 2.69× |
| [M3 Max, NEON only](arm-neon.csv) | 0.796 | 0.707 | **3.687** | ChaCha, 4.63× |

With normal acceleration, AES-128-GCM was **2.29× as fast as ChaCha on the droplet and 2.62× on ARM**. Even on the restricted x86 run, ChaCha's advantage varied from 1.51× at 128 bytes to 3.62× at 1,400 bytes. The two restricted runs change library dispatch inside one process on the same hardware. They illustrate a crossover, without predicting a particular phone's performance. The ARM mask also suppresses extensions beyond AES and PMULL.

**Tunnel impact.** In a [separate historical forwarding experiment](../matched/summary.csv), mixed bursts of 64 with one packet per record reached 1.714 Gb/s with AES-128-GCM and 1.423 with ChaCha, about 17% slower. The batched AES path reached 2.315 Gb/s. That lab used a different implementation from today's supervised worker. Neither the primitive test nor that historical comparison measures the Flutter exit. If crypto consumes half the processing time, even tripling its speed would increase overall throughput by at most 1.5× with the other costs unchanged.

The [point worker experiment](../point/memory.md) also compares both suites with real DTLS sessions and packet adapters. Restricting ARM acceleration reduced the advantage from 4.63× at the primitive level to a 24–30% worker CPU saving for ChaCha in the aligned point worker.

## Security and deployment decision

The [hardware-aware policy](../../FortisWire.md#cipher-selection) prefers `ECDHE-ECDSA-AES128-GCM-SHA256`. This suite is among the [IETF recommendations for TLS 1.2](https://datatracker.ietf.org/doc/html/rfc9325#section-4.2). The second approved suite `ECDHE-ECDSA-CHACHA20-POLY1305` is a standardized [DTLS 1.2 alternative](https://datatracker.ietf.org/doc/html/rfc7905#section-2). It preserves ECDHE key exchange and ECDSA authentication. Both options supply authenticated encryption with a full 128-bit tag. [ChaCha20-Poly1305](https://datatracker.ietf.org/doc/html/rfc8439#section-2.8) uses a 256-bit key and 96-bit nonce. The two constructions have different usage bounds. Key length alone does not establish the strength of the entire connection.

Before production deployment, measure both endpoints together on a real device with limited AES acceleration. Compare throughput, CPU, battery and p99 latency at the same delivery rate. Require explicit suite approval at both ends, test rejection of unapproved suites and verify certificate checks, replay protection and key renewal. Keep nonce management in DTLS and retain full tags. The capability masks below belong only in lab processes.

## Method and reproduction

The London test droplet ran Linux 6.18.66-fortis on one shared x86-64 vCPU with AES-NI, PCLMULQDQ and AVX2. The Apple M3 Max ran ARM64 LinuxKit 6.12.5 with AES and PMULL. Both ran native static binaries. VM scheduling can affect short runs. Compare algorithms within each row.

Each of six rounds rotates algorithm order, initializes one random key per algorithm and checks rejection of a modified tag. The harness reuses contexts with a unique 12-byte nonce per operation under each key. Each size gets 1,024 warm-ups and 30,000 timed encrypt/decrypt pairs with 13 synthetic associated-data bytes, a 16-byte tag and a plaintext comparison. Mixed size cycles through 64, 128, 256, 512, 1,024 and 1,400 bytes, averaging 564. Rate counts plaintext once. Timing includes sampling and excludes handshakes, sockets, packet framing and TUN. The mixed row uses size zero in the raw CSV.

From the node checkout, use the [offline build prerequisites](../../../vpn/README.md) and the verified OpenSSL archive. Build only the required target. Run the corresponding binary on native Linux after checking its SHA256SUMS file. No root privileges or network access are needed for measurement.

```sh
sh vpn/bench/build-crypto.sh x86_64 out-x86
sh vpn/bench/build-crypto.sh aarch64 out-arm

# On the x86 test host
(cd out-x86 && sha256sum -c SHA256SUMS)
out-x86/crypto --record > x86.csv
OPENSSL_ia32cap='~0x200000200000000:~0:~0:~0:~0' out-x86/crypto --record > x86-noaes.csv

# On the ARM test host
(cd out-arm && sha256sum -c SHA256SUMS)
out-arm/crypto --record > arm.csv
OPENSSL_armcap=1 out-arm/crypto --record > arm-neon.csv

# Collect the four files together and validate the results
python3 -B vpn/bench/cipher_report.py arm.csv x86.csv arm-neon.csv x86-noaes.csv > cipher-summary.csv
```

Check stderr for the effective CPU features. The [OpenSSL x86 mask](https://docs.openssl.org/3.5/man3/OPENSSL_ia32cap/) cleared bits 57 and 33 of the first vector, changing it from `0xfffa32234f8bffff` to `0xfdfa32214f8bffff`. This host exposed neither VAES nor VPCLMULQDQ. Check those separately on newer hosts. ARM capabilities changed from `0x87d` to `0x1`.
