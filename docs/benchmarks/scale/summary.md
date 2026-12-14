# Server scale results

Medians of three processes per mode and size. Memory columns show growth from the warm baseline. RSS and heap are KiB per server peer. Kernel is MiB for both processes combined.

| Peers | Mode | Idle RSS | Active RSS | Idle heap | Active heap | Kernel | Setup s | Gbit/s | Server cores | CPU µs/packet | RTT p50 µs | RTT p99 µs |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 100 | library | 87.400 | 87.720 | 143.687 | 128.397 | 0.043 | 0.053 | 1.045 | 0.507 | 1.011 | 5.667 | 11.167 |
| 100 | compact | 76.320 | 81.680 | 96.557 | 99.299 | -0.121 | 0.052 | 1.070 | 0.507 | 0.970 | 5.625 | 8.166 |
| 1,000 | library | 87.996 | 88.220 | 143.811 | 128.515 | 2.176 | 0.555 | 0.912 | 0.735 | 1.614 | 7.292 | 13.750 |
| 1,000 | compact | 77.032 | 82.508 | 96.681 | 99.416 | -0.598 | 0.517 | 1.181 | 0.829 | 1.438 | 6.833 | 8.833 |
| 10,000 | library | 88.036 | 88.286 | 143.823 | 128.527 | 35.707 | 5.325 | 0.829 | 0.785 | 1.916 | 9.958 | 17.667 |
| 10,000 | compact | 77.093 | 82.569 | 96.694 | 99.428 | 45.637 | 5.353 | 0.928 | 0.810 | 1.810 | 9.500 | 13.666 |
