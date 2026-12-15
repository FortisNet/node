# FortisWire tasks

The VPN protocol, workers, Linux driver, tests and research paper live in [FortisNet/fortiswire](https://github.com/FortisNet/fortiswire). Read the [engineering guide](https://github.com/FortisNet/fortiswire/blob/main/docs/FortisWire-agent-guide.md) in the sibling fortiswire checkout. Node OS owns the service and image integration. The Flutter app lives in FortisNet/vpn.

Keep VPN listeners and authentication out of the Node HTTP service. Run `python3 -B scripts/generate_api_docs.py --check` and `python3 -B tests/retired_routes_test.py` against a built Node when changing the HTTP routes.
