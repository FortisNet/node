# C++23 production code

Implement production code in C++23 only. This includes services, agents,
scheduled jobs and any program invoked by the system, even under tools/.
Use Python only for tests and offline helper tools. Never ship it as a
runtime dependency. Do not introduce Go sources or a Go toolchain.

For any other language or exception, first explain why C++23 is insufficient,
identify the affected files and scope, and wait for explicit user approval.
Existing code or a previous narrow exception does not grant general approval.
Continue independent C++23 work while waiting.

# FortisWire tasks

The VPN protocol, workers, Linux driver, tests and research paper live in [FortisNet/fortiswire](https://github.com/FortisNet/fortiswire). Read the [engineering guide](https://github.com/FortisNet/fortiswire/blob/main/docs/FortisWire-agent-guide.md) in the sibling fortiswire checkout. Node OS owns the service and image integration. The Flutter app lives in FortisNet/vpn.

Keep VPN listeners and authentication out of the Node HTTP service. Run `python3 -B scripts/generate_api_docs.py --check` and `python3 -B tests/retired_routes_test.py` against a built Node when changing the HTTP routes.
