# Node performance measurements

These local measurements isolate specific operations. They do not predict total server throughput, resident memory or cloud latency.

## Request processing

The table gives median elapsed microseconds per operation over three interleaved trials on macOS. The four-reader row divides total wall time by completed lookups across all threads.

| Operation | Before | After | Change |
| --- | ---: | ---: | ---: |
| Literal GET | 6.992 | 4.207 | −40% |
| Parameterised GET | 6.726 | 5.255 | −22% |
| Cached scope, one reader | 1.520 | 1.519 | <1% |
| Cached scope, four readers | 2.674 | 0.395 | −85% |

- The [router](../src/http/http_server.cpp) trial used 150 synthetic GET routes, every third one parameterised. Each trial sent 30,000 requests per path through a local socket pair, dispatched the request, and checked the HTTP response. The targets were entries 149 and 147, counting from zero. These late entries favour indexing. The comparison used the parent of 7258dc6 and that change.
- The [wallet scope](../src/wallet/sync_scope.cpp) trial used 64 accounts on one device, a primed cache, per-thread arenas and 25,000 lookups per thread. Only copying the cached blob and capturing its dimensions require the shared lock on a hit. The test excludes authentication and network processing.
- [Wallet sync](../src/wallet/sync_route.cpp) now uses 96 inline JSON tokens (2,304 bytes on this build). Larger JSON bodies request at most one token per input byte up to the existing 8,192-token limit. The previous full allocation was 192 KiB. This is scratch capacity, not a measured RSS saving. A validated cursor at the [journal watermark](../src/wallet/sync_journal.cpp) skips account scans.
- [HTTPS admission](../src/app/https_listener.cpp) uses two bytes per connection for TLS queue indices and two bytes per rate entry for lookup hints. This adds 1.5 KiB at 256 connections and 24 KiB at 4,096, excluding vector metadata. A collision falls back to the authoritative table. A batch reuses free slots and recounts when the peer changes. The queue costs one scan plus heap construction and one logarithmic pop per attempted handshake.
- [Price publication](price-snapshot.md) still checks every second. Unchanged generations can skip rebuilds until a time boundary or a ten-second reconciliation. Out-of-band writes that bypass both change signals may take up to that reconciliation interval plus scheduling delay to appear.

## Linux readiness

Run from the node repository on Linux with a file descriptor limit above 8,196.

```sh
c++ -O2 -std=c++17 tests/https_readiness_benchmark.cpp -o /tmp/readiness
/tmp/readiness
```

One Linux ARM64 container run with GCC 13.3. Each value is mean microseconds per zero-timeout wait over 1,000 iterations on already registered local stream sockets.

| Sockets | poll, one ready | epoll, one ready | poll, all ready | epoll, all ready |
| ---: | ---: | ---: | ---: | ---: |
| 64 | 2.231 | 0.153 | 1.822 | 0.698 |
| 256 | 9.404 | 0.144 | 9.083 | 2.978 |
| 1,024 | 43.353 | 0.134 | 43.546 | 14.986 |
| 4,096 | 322.447 | 0.147 | 296.273 | 104.962 |

Keep the existing poll backend for now. The [benchmark](../tests/https_readiness_benchmark.cpp) holds readiness constant and excludes registration, mode changes, deadline scans, TLS and worker wakeups. The next experiment should compare Linux reactors under connection churn and idle keep-alive traffic, tracking CPU per request, p99 latency, memory and timeout correctness. Retain the portable backend for other systems.
