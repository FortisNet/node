# Local lifecycle results

All three runs returned to their starting descriptor counts after 8,192 renewals each. Median combined peak RSS was 58.60 MiB after setup and 60.53 MiB by teardown.

Median receive thread CPU per packet with 1,000 connected sessions. Negative change means less CPU.

| Ready | poll µs | epoll µs | Change |
|---:|---:|---:|---:|
| 1 | 40.066 | 1.516 | -96.2% |
| 10 | 5.038 | 1.078 | -78.6% |
| 100 | 1.542 | 1.054 | -31.7% |
| 1,000 | 1.056 | 1.107 | +4.8% |
