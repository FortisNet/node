# FortisWire core

Build this subtree independently with a C++20 compiler. No socket, OpenSSL, Linux or Node dependency is needed for these targets.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix "$PWD/stage"
```

Consumers use `find_package(FortisWire CONFIG REQUIRED)` and link `FortisWire::fortiswire`. Include `<fortiswire/api.h>` for ABI 1. The C API checks plaintext record structure and routes. Its self-test exercises aggregate encoding and rejection of malformed padding. Neither operation authenticates a peer or establishes a VPN.

For C++ applications, `packet.hpp` owns bounded storage, `record.hpp` implements framing, `adaptive.hpp` classifies drains and `worker.hpp` binds an owner and a generation to a transport and expiring lease. Supply a transport implementing the contract in the [lab guide](../README.md). A consumer may borrow decrypted packet spans only during its callback. The supervised Linux process owns TUN descriptors and its DTLS transport separately.
