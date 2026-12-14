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

## Connection policy

The portable `vpn::canConnect(key, policy)` function borrows opaque bytes only for the duration of the call. It denies a missing policy. The [Linux session engine](../include/session_engine.hpp) checks this policy on admission and renewal. Certificate pinning, association checks, route validation and lease deadlines still apply. A trusted enrollment service must bind an authorized key to the supplied peer and lease before any production deployment.

The desktop fixture in `preview.cpp` exports `fw_preview_can_connect` only when the desktop build explicitly enables `FORTISWIRE_DESKTOP_PREVIEW` in Debug. The macOS embed script adds this source only to Debug. The test callback accepts any byte string, including empty input. It never opens a socket or persists a key. Release libraries and the Linux worker omit it.
