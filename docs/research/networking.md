# Network and allocation candidates

See [pinned files, functions and licence inventory](sources.md). Use [UDP guidelines](https://www.rfc-editor.org/rfc/rfc8085) and [datagram PMTU discovery](https://www.rfc-editor.org/rfc/rfc8899). Congestion management and validated path size are outstanding for Internet use.

| Boundary | Candidate and evidence needed |
|---|---|
| Linux sockets | Connected UDP and mmsg first. Compare epoll on many idle descriptors. liburing recvmsg can share submission rings but requires tracking completion lifetime and cancellation. |
| NIC rings | AF_XDP consumes UMEM descriptors through producer and consumer rings. Confirm driver zero-copy support, fallback, fill starvation and attach policy. DPDK burst RX uses mbufs and PMDs. Netmap exposes packet rings. F-Stack brings an entire stack. All need equivalent policy, counters and rollback. |
| Workers | Seastar submit_to motivates worker affinity and explicit cross-core messages. Start with a fixed worker-local arena. Compare mimalloc heaps and jemalloc arenas only if allocation profiles warrant it. Do not pin unverified virtual cores. |
| Generators | iperf3 measures stream/datagram throughput, Pktgen-DPDK provides externally paced loads, Google Benchmark isolates CPU work. Require a separate generator and sink to find saturation. Neither a memcpy loop nor a virtual NIC describes physical capacity. |

## Distribution checks

Review each pinned file and dependencies again at release. MIT/BSD/ISC generally require retaining copyright and licence notices. Apache-2.0 adds conditions on modifications, attribution and applicable notices. MPL-2.0 has file-level source obligations. GPL/LGPL distribution can require corresponding source and relinking arrangements. Mixed trees need file-level review. No kernel, proxy or VPP code is linked here. The lab links the system OpenSSL 3 libraries. Include applicable Apache-2.0 licence and notices before distribution. This is a preliminary engineering inventory.
