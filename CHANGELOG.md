# Changelog

What changed for someone who runs, builds or talks to the node. The format
follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).
Numbered releases use the published version as their Git tag.

## Unreleased

### Added

- WireGuard enrollment can return a ready IPv4 exit profile with a default
  route and DNS servers alongside the private HTTPS route.

- Direct HTTPS can serve a second configured IPv4 address when the IP
  certificate covers both addresses. The configured DNS hostname can
  continue to use its own certificate.

- **Sandbox service.** The node rents out sandboxes:
  `POST /api/v1/sandbox/sandboxes` creates one, the owner uploads
  applications with `PUT .../applications/APP`, and every path below
  `/sandbox/SANDBOX/APP/` is answered by the application, which runs on the
  host under gVisor without a network
  ([docs/sandbox-control.md](docs/sandbox-control.md#the-sandbox-service)).
  It is the ninth service: on by default, switched with
  `--disable-service sandbox`, with a page at `/sandbox` that charts its
  traffic. A grant token stands in for payment, and without one nobody can
  create a sandbox.
- The router matches every path below a route that ends in `/*`.
- **Sandbox client: output, extension, removal and features.**
  `fortis-node sandbox SOCKET output|extend|remove|features` read a job's
  output from a position, extend a running job's time limit, delete a
  finished job and ask a broker what it supports
  ([docs/sandbox-control.md](docs/sandbox-control.md)). They need the
  broker of a FortisNet Node OS that has these operations; an older broker
  answers `bad_request`. The node still has no public route that runs a
  workload.

- The node as a public repository: the C++23 server, its tests, its release
  build and its documentation. It was developed privately and is published
  here without its earlier history.

### Added

- **Connection and worker ceilings as settings.** `FORTIS_HTTPS_MAX_CONNECTIONS`
  (default 256, at most 4,096), `FORTIS_HTTPS_MAX_CONNECTIONS_PER_ADDRESS`
  (default 224) and `FORTIS_HTTP_MAX_WORKERS` (4 to 32). Four workers always
  run. The pool starts more while requests wait and retires them when they
  are unused. Without the setting the maximum is four per processor, at
  least 8 and at most 32. `FORTIS_HTTP_MAX_WORKERS=4` keeps the fixed pool.
  [docs/native-https.md](docs/native-https.md#connection-and-worker-ceilings)
  states the ranges and what a connection costs in memory.
- **A wallet contract test** (`tests/wallet_contract_test.cpp`) pinning what
  the wallet application needs from the node's formatting: millisecond
  fields are written as integer literals, and dates go out as ISO 8601 to
  the millisecond and are read back from the form the wallet sends.

### Changed

- Outbound HTTPS reuses connections. A TLS connection to a provider stays
  open after a cleanly framed response and carries the next request to the
  same host, which skips the DNS lookup, the connect and the TLS handshake:
  on loopback a request costs about 35 µs of client CPU instead of about
  880 µs. At most 16 idle connections are kept, 4 per host, each for at most
  30 seconds idle and 5 minutes in all. A `GET` that fails on a pooled
  connection before any answer is sent again once on a new connection; a
  `POST` is never sent twice. The TLS diagnostic probe always uses a new
  connection.
- Inbound HTTPS requires TLS 1.3 and prefers `X25519MLKEM768` with
  classical key exchange available for TLS 1.3 clients.

The node no longer reproduces any behaviour of the JavaScript server it was
ported from. Three rules that a client or a provider integration can observe
are now the node's own, and smaller:

- **Dates the node accepts.** A date string is read only as ISO 8601 /
  RFC 3339 (`2026-01-02`, `2026-01-02T03:04:05.123Z`, a `T`, `t` or one
  space as separator, 1 to 9 fraction digits, zone `Z` or `±HH:MM` or
  `±HHMM`, no zone means UTC) or as RFC 822 / 1123 / 2822
  (`Fri, 02 Jan 2026 03:04:05 GMT`, numeric offsets and the North American
  zone names). Free forms that used to parse ("Jan 2, 2026", `GMT+1`,
  six-digit years, hour 24, a 30th of February rolling into March) are now
  "no date": in a request they are refused, in a provider reply or a feed
  the date is treated as missing. The wallet's
  `toUtc().toIso8601String()` dates are unaffected.
- **Internationalised domain names are refused.** A URL whose host contains
  a non-ASCII character, a percent-encoded non-ASCII byte or an `xn--`
  label is not a URL to the node: such feeds and images are not fetched and
  such provider links are not passed on. ASCII hosts behave as before.
- **Case folding is ASCII only.** Token search matches case-insensitively
  for `A-Z` only (`éth` does not find `ÉTH`), and display symbols are
  upper-cased in ASCII only (`ß` stays `ß`, it is no longer `SS`).
  Identifiers were already ASCII and are unchanged.

Unchanged: dates the node sends are ISO 8601
(`YYYY-MM-DDTHH:mm:ss.sssZ`), millisecond fields in JSON are integer
literals, and no protobuf field changed.

### Removed

- The node no longer accepts client crash reports. Both former POST paths,
  `/api/v1/operations/crash-reports` and `/v1/crash-reports`, return HTTP 404.
  Previously stored reports expire on their existing schedule.

- `src/compat/`: the emulations of the V8 date parser, of Unicode case
  mapping and of IDNA, with their generated tables and the vendored Ada IDNA
  source. The URL parser and the bounded pattern matcher moved to
  `src/codec/` (`url`, `bounded_regex`).

### Removed before publication

- Test fixtures that held recorded content from news publishers, and the
  tests that replayed them.
- Apple's documentation sample used by one attestation test case.
- Records and tools of the private refactoring, and notes about one
  particular server.

## [0.0.6] - 2026-12-08

- Fall back to DEX Screener and DeFiLlama for token discovery on supported EVM
  networks and Cardano when CoinGecko cannot provide results.
- Report incomplete token searches in JSON and protobuf without caching them.
- Show CoinGecko HTTP 429s and local rate-limit rejections separately in
  `/statusz` and the dashboard.

## [0.0.5] - 2026-12-08

Release build for the Node OS `v0.6.0` image pin. It carries the same Node
runtime sources as `0.0.4`.
