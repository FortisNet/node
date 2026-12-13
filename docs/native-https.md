# Native HTTPS ingress

The node can terminate TLS itself, without a reverse proxy. This document describes the built-in HTTPS listener: its design, its limits, how to configure it, how certificates are supplied and rotated, and how to test it. Operators who expose a node directly to the internet and developers who change `src/app/https_listener.cpp` need it.

On a host built from [FortisNet Node OS](https://github.com/FortisNet/node-os), the orchestrator obtains and renews the certificate, opens the public ports and writes this configuration. The sections below describe the node's side of that interface.

## Design

`HttpsListener` ([src/app/https_listener.h](../src/app/https_listener.h)) is a single nonblocking reactor thread. It owns every public socket and TLS context.

- **Handshakes and uploads stay in the reactor.** The reactor performs TLS handshakes and accumulates each request until it is complete and admitted. Only then does it queue the request for the application workers. A slow handshake, a slow upload or an idle keep-alive connection never occupies a worker.
- **Idle waiting.** With no client slots occupied, the reactor polls only listeners and control descriptors for up to 100 ms. Activation, reload, shutdown and new connections wake it directly. If the signal pipe is unavailable it keeps the 10 ms fallback. Active connections retain the shorter timer and buffered input runs immediately.
- **Fairness.** Each reactor turn has a byte budget and an accept budget, so one busy connection cannot starve the others.
- **Health bypass.** A complete `/healthz` request is dispatched through a separate health-only router. It does not use the application workers, the route lock or the admission queue.
- **One parser.** The reactor uses the same `RequestParser` as the plain listener. Its `Head` entry point validates the request line and headers before any body memory is allocated.
- **Strict paths.** The reactor decodes the path once. It refuses control characters, backslashes, dot segments, repeated slashes, leftover percent escapes and encoded `?` or `#`. It then refuses the whole `/probe` namespace. The original target is passed on unchanged; the reactor never rewrites a request into a different route.
- **Ordered requests.** A connection serves one request at a time. Pipelined bytes are kept within the header bound and dispatched in order. A reserved response completes before the next request starts. Malformed framing closes the connection.
- **Low latency.** Accepted sockets use `TCP_NODELAY`, so TLS records of one response are not delayed by the peer's delayed acknowledgment.
- **Date header.** The response writer adds a UTC `Date` header, as [RFC 9110 section 6.6.1](https://www.rfc-editor.org/rfc/rfc9110#name-date) requires of an origin server.

### Ownership

`HttpTransport` ([src/http/http_transport.h](../src/http/http_transport.h)) is a small I/O interface registered by file descriptor in a bounded table. The reactor owns the socket and the TLS context. A worker or a response writer borrows the transport exclusively while it handles the request. `CloseHttpConnection` returns a TLS connection to the reactor instead of destroying it. No two threads read or write TLS records on one context at the same time. The node never peeks at the raw socket of a TLS connection: deadlines and the final write detect a disconnected client.

On shutdown the node interrupts the sockets, then joins the workers, the service owners and the response handoff, and only then frees the reactor.

## Behavior and limits

The constants are in [src/app/https_listener_internal.h](../src/app/https_listener_internal.h). Configurable limits retain the previous behavior by default. See [Connection and worker ceilings](#connection-and-worker-ceilings).

| Subject | Policy |
| --- | --- |
| TLS | OpenSSL in server mode. TLS 1.3 minimum. Prefers `X25519MLKEM768` with classical groups available. Forward-secret AEAD cipher suites only. Session tickets disabled |
| Certificate selection | SNI equal to the configured domain selects the domain certificate. The address certificate is the default. Any other SNI is refused |
| ALPN | `http/1.1` only. HTTP/2 is not offered |
| Address family | IPv4 |
| Connections | 256 in total and 224 per client address by default. Both are settings: `FORTIS_HTTPS_MAX_CONNECTIONS` (64 to 4,096) and `FORTIS_HTTPS_MAX_CONNECTIONS_PER_ADDRESS` (1 to the total). TLS connections and connections to the HTTP port count together |
| Handshakes | One eighth of the connection total at a time, at least 32 and at most 256: 32 by default. Others wait, oldest first, inside the connection limit. Three seconds from accept to completion, including waiting time. See [Handshakes after a restart](#handshakes-after-a-restart) |
| Request size | 16 KiB of headers, 512 KiB body. Five seconds to receive the complete request |
| Uploads | 32 requests with a body at a time, 8 per client address, admitted before body memory is allocated. Over the limit: `503` |
| Request rate | 100 requests a second per client address with a burst of 400. Over the limit: `429`. `/healthz` is exempt |
| Rate state | Two client entries per connection of the total: 512 by default. An entry idle for 60 seconds can be reused. A request from an address that finds no entry is refused with `429` |
| Keep-alive | 15 seconds idle by default, adjustable with `FORTIS_HTTPS_KEEP_ALIVE_IDLE_SECONDS`. At most 100 requests per connection |
| Application requests | At most the connection total less 32 admitted at a time (224 by default), then a queue as large as the connection total (256 by default) and the HTTP workers: four, or up to `FORTIS_HTTP_MAX_WORKERS` under load |
| Framing | `Content-Length` only. `Transfer-Encoding` is refused. `Expect` is refused with `417`. A body on `GET`, `HEAD` or `OPTIONS` is refused with `405` |
| Host | The configured domain or address, optionally with a numeric port. Anything else: `421` |
| Reactor writes | Health, error and redirect replies written by the reactor never wait for the socket to become writable |

These limits bound resource use. They do not guarantee that a new client can connect while all handshake or connection slots are in use. Connections that are already established and the separate health port keep working in that case.

### TLS version and key exchange

Public HTTPS rejects TLS 1.2 during the handshake. With TLS 1.3, the
listener prefers `X25519MLKEM768`. If the client advertises that group
without sending its key share, the listener can request the hybrid share.
A TLS 1.3 client offering only a supported classical group can still
connect. The policy applies to the configured hostname and every
configured IPv4 address covered by its certificate.

The hybrid group protects key agreement. The listener still authenticates
itself with the configured certificate chain. ML-DSA authentication through
Merkle Tree Certificates is a future phase. Hybrid-only enforcement also
depends on verified support from Fortis clients and operational probes,
including the Node OS readiness client.

On a managed host, the signed Node release supplies the policy for normal
service. The separate Node OS maintenance listener supplies the policy
during update and rollback handovers. Qualify both together. See the
[Node OS HTTPS rollout and verification guide](https://github.com/FortisNet/node-os/blob/main/docs/https-policy.md).

### Connection and worker ceilings

These settings are read once at startup. A value outside its range stops startup with a message that names the variable and the range.

| Variable | Default | Range | Meaning |
| --- | --- | --- | --- |
| `FORTIS_HTTPS_MAX_CONNECTIONS` | 256 | 64 to 4,096 | Connections the listener holds at once. The queue of admitted requests has the same size, never less than 256, in plain HTTP mode too |
| `FORTIS_HTTPS_MAX_CONNECTIONS_PER_ADDRESS` | 224, or the total less 32 if that is smaller | 1 to the total | Connections one client address may hold |
| `FORTIS_HTTPS_KEEP_ALIVE_IDLE_SECONDS` | 15 | 1 to 120 | Seconds a reusable HTTPS connection can remain idle between requests |
| `FORTIS_HTTP_MAX_WORKERS` | Four per processor, at least 8 and at most 32 | 4 to 32 | The most HTTP workers the pool may run. `4` keeps the pool fixed |

Raising the total does not raise the limit per address: one address still gets 224 connections unless the second variable is set. Raise the limit per address only when many users reach the node from one address, for example behind one translating gateway. The number of handshakes at a time follows the total ([Handshakes after a restart](#handshakes-after-a-restart)). The handshake deadline, the upload limits and the request-rate limit do not change with these settings.

A total above 256 needs one file descriptor per connection. The node then raises its own soft limit on open files to the total plus 256 when the hard limit allows, and refuses to start when it does not. Give the node a hard limit of at least that value (`LimitNOFILE` in a systemd unit, `--ulimit nofile` for a container).

**Keep-alive.** A monitor that polls every 60 seconds can reuse one HTTP
client with an idle timeout of 75 seconds on both the node and client.
Allow for scheduling jitter. Each idle connection still occupies a connection
slot and retains its socket and TLS state.

**Workers.** Four workers always run. Without `FORTIS_HTTP_MAX_WORKERS` the maximum follows the machine: four per processor, at least 8 and at most 32, so a host with one or two processors may run 8 and one with four may run 16. With a maximum above 4, the pool starts one more worker each time a request is queued and no worker is idle, up to the maximum. A worker that was not needed at any moment of a 30-second window retires at the end of the window, so an unused worker leaves 30 to 60 seconds after its last use, and the pool returns to four. Each worker has a 256 KiB stack. The rule is in [src/app/http_worker_scaling.h](../src/app/http_worker_scaling.h). With a maximum of 4 the pool never starts or retires a thread. More workers help when workers wait: for a slow client to take a response, or for a route that calls the host. Most routes run one at a time under the route lock, so more workers do not make those routes faster. A request still waits at most one second in the queue before it is refused with `503`.

### Handshakes after a restart

When the node restarts, its clients reconnect together. The reactor performs a limited number of TLS handshakes at a time; the other new connections wait in their slots, oldest first, without TLS buffers. A connection that has not completed its handshake three seconds after it was accepted is closed, and the client must connect again.

The limit follows `FORTIS_HTTPS_MAX_CONNECTIONS`: one eighth of the total, never fewer than 32 and never more than 256.

| Connection total | Handshakes at a time |
| --- | --- |
| 64 to 263 (default 256) | 32 |
| 512 | 64 |
| 1,024 | 128 |
| 2,048 | 256 |
| 4,096 | 256 |

A handshake holds its slot while the node waits for the client's answer, so the limit matters most for clients on a slow path. In a test with the previous Mbed TLS backend, 1,000 clients connected within one second to a node with a total of 2,048, and each client's messages reached the node 0.2 seconds late. With 32 handshakes at a time, 443 and 472 clients completed in two runs and the others reached the deadline. With 256, all 1,000 completed in every run, the slowest after 1.5 seconds.

One thread performs all handshakes, so more slots do not make the node compute faster. The cap of 256 bounds the handshake work between two visits to the established connections. While it works through handshakes, the reactor takes waiting clients from the listener after every 32 handshake steps, so the kernel's queue of connections that are not yet accepted does not fill during that work.

The limits per client address are unchanged: one address still holds at most 224 connections by default, whatever their state. The three-second deadline is unchanged too. It counts the time a connection waits for a slot, so on a host whose processor completes fewer handshakes in three seconds than clients arrive, the excess clients are closed at the deadline and connect again.

### Memory

The connection and handshake limits bound how many sockets and TLS sessions
can hold memory. Clients waiting for a handshake slot have no TLS session
yet. Active connections can also hold up to 16 KiB of request headers and,
within the upload admission limit, a 512 KiB request body. An idle connection
is closed after the configured keep-alive interval. Include kernel socket buffers when sizing a host.

Error bodies and logs contain no credentials and no request payloads. Once a minute the reactor logs totals of accepted and rejected connections, failed handshakes, expired connections and protocol refusals. It records no client addresses.

### The HTTP port

A second listener (`FORTIS_HTTP_REDIRECT_PORT`, default 8082) accepts plain HTTP. It never dispatches API requests. It does two things:

- For `GET` or `HEAD` under `/.well-known/acme-challenge/`, it serves the named file from `FORTIS_ACME_CHALLENGE_DIR`. The token may contain only letters, digits, `_` and `-`, at most 128 characters. The file must be a regular file of at most 4,096 bytes and must not be a symbolic link.
- For every other request it answers `308` with the same target on `https://` and the configured domain, or the address when no domain is configured.

## Configuration

The listener is enabled when `FORTIS_HTTPS_CERT_DIR` is set. An invalid configuration stops startup.

| Variable | Meaning |
| --- | --- |
| `FORTIS_HTTPS_CERT_DIR` | Absolute path of the certificate directory (see below). Setting it enables HTTPS on the main port |
| `FORTIS_HTTPS_IP` | The node's public IPv4 address. Required. Used for the default certificate and the `Host` check |
| `FORTIS_HTTPS_DOMAIN` | The node's DNS name, lower case. Optional. Without it the node serves only the address certificate |
| `FORTIS_HTTP_REDIRECT_PORT` | Port of the plain HTTP listener. Default 8082 |
| `FORTIS_ACME_CHALLENGE_DIR` | Directory of ACME HTTP-01 challenge files. Optional |
| `FORTIS_HEALTH_PORT` | Port of a separate plain `/healthz` listener for the supervisor. Optional. Do not publish it |
| `FORTIS_HTTPS_MAX_CONNECTIONS` | Connections held at once. Default 256. See [Connection and worker ceilings](#connection-and-worker-ceilings) |
| `FORTIS_HTTPS_MAX_CONNECTIONS_PER_ADDRESS` | Connections one client address may hold. Default 224 |
| `FORTIS_HTTP_MAX_WORKERS` | The most HTTP workers. Default: four per processor, from 8 to 32. `4` keeps the pool fixed |
| `FORTIS_CA_BUNDLE_PATH` | CA bundle used to verify the node's own certificates at load time. Default `/etc/ssl/certs/ca-certificates.crt` |
| `FORTIS_LISTEN_FDS` | `PORT=FD,...`: listeners that the host has already opened. When set, the node binds nothing itself |

The main port is the program's port argument or `PORT`. Example for a node reachable as `node.example.org` at `203.0.113.10`, with the host mapping public ports 443 and 80 to 8080 and 8082:

```sh
FORTIS_HTTPS_CERT_DIR=/certificates
FORTIS_HTTPS_DOMAIN=node.example.org
FORTIS_HTTPS_IP=203.0.113.10
FORTIS_HTTP_REDIRECT_PORT=8082
FORTIS_ACME_CHALLENGE_DIR=/acme
FORTIS_HEALTH_PORT=8081
```

## Certificate layout and reload

The host supplies one directory:

```
/certificates/current -> generation-...
/certificates/generation-.../domain.pem
/certificates/generation-.../domain.key
/certificates/generation-.../ip.pem
/certificates/generation-.../ip.key
```

`domain.pem` and `domain.key` are needed only when `FORTIS_HTTPS_DOMAIN` is set. `current` is a symbolic link to one generation directory. The node's user must be able to read the files. Each file is at most 64 KiB. A private key must not be readable by group or others. Supply the directory as a whole, not individual files, so that a new generation becomes visible without restarting the node.

The node loads certificates at startup and on `SIGHUP`:

1. It opens `current` once and reads all files relative to that one directory. A switch of the link during loading cannot combine a new certificate with an old key.
2. It refuses symbolic links and files that are not regular files.
3. It parses each chain and key, checks that they match, verifies the chain against the CA bundle for the configured name or address, and checks that the certificate allows server authentication.
4. If everything is valid, the new generation becomes active for new connections at once. Existing connections keep the generation they started with.
5. If anything is invalid, the node keeps the generation it has and logs `Certificate reload refused; retaining active generation`.

A successful reload logs `Certificate generation activated`. Changing the link without sending `SIGHUP` activates nothing. At most four generations are alive at a time; a reload beyond that is refused until old connections finish, and can be retried.

To rotate a certificate: write a new generation directory, switch `current` to it atomically, send `SIGHUP`, and check the log line. Keep the previous generation until the new one is confirmed. Obtaining and renewing certificates is the host's job.

## Development enrollment

Development enrollment is accepted only from loopback and private addresses. Behind a reverse proxy on the same machine every client appears local. With built-in HTTPS the node sees the real client address, so a development enrollment from a public address is refused with `DEVELOPMENT_ATTESTATION_LOCAL_ONLY`. This is intended. Do not work around it by trusting forwarding headers or by allowing development attestation from public addresses.

To run the load and probe tools against a remote development node, forward a local port to the node's HTTPS port over SSH and pass it to the tools. Only the enrollment connections use the tunnel. TLS still verifies the server's real name, and measured requests use the public address directly.

```sh
ssh -N -L 9443:127.0.0.1:443 USER@ADDRESS
python3 tests/public_price_device_probe.py --base-url https://node.example.org --enrollment-tunnel-port 9443
python3 tests/portfolio_load_test.py --base-url https://node.example.org --allow-remote \
  --enrollment-tunnel-port 9443 --users 100 --mode mixed --require-snapshot \
  --warmup --rounds 3 --interval 30
```

## Testing

```sh
make https-unit-tests        # listener, TLS, transport and worker pool unit tests
make https-unit-coverage     # the same tests with a coverage report
python3 tests/incoming_https_test.py build/fortis_node --handoff-binary build/incoming_https_fixture
./build/http_boundary_fuzz_test
```

[native-https-unit-tests.md](native-https-unit-tests.md) describes what the unit tests cover.
The TLS suite checks hybrid preference when a client sends a classical
key share first, as well as a hybrid-only offer and classical fallback.
`tests/incoming_https_test.py` starts the real program with a generated CA.
It checks the TLS 1.2 protocol alert, verified TLS 1.3, request limits,
redirects, challenge files, and certificate reload over real sockets.

To run the integration and fuzz tests under AddressSanitizer:

```sh
python3 scripts/sanitize.py asan build build/fortis_node build/incoming_https_fixture build/http_boundary_fuzz_test
python3 scripts/sanitize.py asan run python3 tests/incoming_https_test.py build/fortis_node --handoff-binary build/incoming_https_fixture
python3 scripts/sanitize.py asan run ./build/http_boundary_fuzz_test
```

`http_boundary_fuzz_test` runs a fixed mutation corpus against the request parser and needs no network. The same file exports `LLVMFuzzerTestOneInput`; compile it with `FORTIS_LIBFUZZER` and Clang's fuzzer, address and undefined-behavior sanitizers for coverage-guided fuzzing.

These tests run on one machine with generated certificates. They do not measure real provider behavior or mobile network performance.
