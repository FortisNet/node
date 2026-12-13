# VPN measurements

- Local WireGuard control gate passed. No production benchmark has run.
- [Raw UDP and Go benchmarks](docs/benchmarks/baseline.md) with machine-readable measurements.
- [mmsg](docs/benchmarks/batch.csv), 1,024 warmups then 30,720 packets per trial. Sample times cover a complete group. Mixed median 1.13/2.08/2.60/2.79 Mpps for 1/4/16/32 packets. The single-message vector path lost to ordinary send/recv. Keep ordinary sockets for sparse sessions. A 32-wide drain has larger tail latency. Do not hold packets to fill a group.
- [Primitive costs](docs/benchmarks/crypto.csv), OpenSSL 3.0.13, 1,024 warmups then 30,000 seal/open checks per trial. Fresh random key per suite and unique IVs. No wire bytes, handshake or AAD. Mixed median 2.39 M/s AES-128-GCM, 2.30 M/s AES-256-GCM, 0.91 M/s ChaCha20-Poly1305. Modified tags rejected. No claim for x86.
- [LinuxKit kernel WireGuard](docs/benchmarks/kernel.csv) ran with disposable local peers and Node OS userspace tools. Reproduce with sh vpn/bench/run-kernel.sh. The process CPU counter excludes work in kernel threads. See the baseline notes before comparing rates.
