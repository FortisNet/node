# Sandboxed workloads: the node's control client

A Linux host can run bounded workloads in gVisor sandboxes next to the node. This document describes the part of that system that is in this repository: the client with which the node asks a local broker to start a job, read its output, extend it, stop it and remove it. Developers who change `src/operations/sandbox_socket.cpp` or `src/operations/sandbox_control.cpp`, and operators who connect a node to a sandbox broker, need it.

The sandbox manager itself is not in this repository. The `fortis-sandbox` program (manager, supervisor and broker), its installation policy, its service templates and the gVisor packaging are in the [`sandbox/` directory of FortisNet Node OS](https://github.com/FortisNet/node-os/tree/main/sandbox). Provisioning a host, the request and its limits, isolation settings and job records are in [its sandbox documentation](https://github.com/FortisNet/node-os/blob/main/docs/sandbox.md).

## Boundaries

```mermaid
flowchart LR
  N["Node process<br/>unprivileged user"] -->|"Unix socket, one request per connection"| B["Broker<br/>root, separate program"]
  N -.->|"program file, by job ID"| S["Spool directory<br/>owned by the node's user"]
  S -.->|"copied and hashed"| M
  B --> M["Sandbox manager and supervisor"]
  M --> G["gVisor sandbox<br/>no network, read-only root, CPU and memory limits"]
```

- The node stays unprivileged. It needs no root, `sudo`, setuid program, container runtime socket or extra Linux capability. It needs only access to one Unix socket.
- The client is a local command of the node executable and a C++ function. The [sandbox service](#the-sandbox-service) is what offers sandboxes over HTTP, and it holds the rules for who may use them. It is one of the node's services, on by default, and can be switched off.
- The broker decides what may run. A request names an approved image, arguments and resource requirements. It cannot select the runtime, enable networking, mount host files, pass environment variables or attach devices.
- A request can name one program file by its SHA-256. The node writes that file into the spool directory (`/var/lib/fortis-sandbox-spool`) under the job's ID before it sends the request. The manager copies the file, refuses one whose hash differs, and deletes it from the spool. The spool is the only place where the node hands the sandbox any bytes besides the request.
- The broker authorizes one host user. It is not a boundary between tenants: every process that runs as the node's user is trusted equally. Whatever exposes the client to public requests must itself keep one tenant's jobs from another, as the sandbox service does. Do not run workloads as the node's user.
- The client works only on Linux. On other platforms it refuses every request.

## Authenticated local node control

### Command

The node executable handles the `sandbox` command before it starts anything else. It does not load the server configuration or open the store.

```sh
fortis-node sandbox SOCKET start SPEC.json
fortis-node sandbox SOCKET status JOB_ID
fortis-node sandbox SOCKET stop JOB_ID
fortis-node sandbox SOCKET output JOB_ID [POSITION]
fortis-node sandbox SOCKET extend JOB_ID TOTAL_SECONDS
fortis-node sandbox SOCKET remove JOB_ID
fortis-node sandbox SOCKET features
fortis-node sandbox SOCKET call JOB_ID METHOD PATH
```

`SOCKET` is the absolute path of the broker's socket, for example `/run/fortis-sandbox/node.sock`. In a development checkout the program is `build/fortis_node`.

`SPEC.json` must be a regular file, not a symbolic link, of at most 16 KiB. The node sends its bytes unchanged; the broker validates the schema.

The command prints the broker's reply, one JSON object, on standard output. For `output` the reply is one JSON line, `{"from","to","skipped","total","state"}`, followed by the job's output from stream position `from` up to `to`, exactly as the job wrote it. `POSITION` is 0 when absent.

| Exit code | Meaning |
| --- | --- |
| 0 | The broker answered `ok` or `accepted` |
| 1 | The broker refused the request |
| 2 | Local failure: wrong arguments, unreadable spec, failed authentication, transport error or timeout. The message on standard error is fixed and names no paths or arguments |

`call` does not go to the broker. It sends one HTTP request to a job's application and prints the answer as the application wrote it ([Calling an application](#calling-an-application)).

### Authentication

No secret is stored or sent. Both sides rely on credentials that the kernel reports.

Before the client sends anything, it checks that:

1. the socket path is absolute and normalized;
2. `/` and every parent directory of the socket are owned by root and not writable by group or others;
3. the socket is a socket, has mode `0600` and is owned by the user the node runs as;
4. the process at the other end runs as root, according to `SO_PEERCRED`.

The broker in turn reads the client's user ID from `SO_PEERCRED` and serves only the user it was started for.

These credentials are taken when the connection is made. They identify a user, not a program.

When the node runs in a container, mount the directory that contains the socket, read-only, not the socket file: a mount of the file would keep pointing at the old socket after the broker restarts. The node's user ID must be the same inside and outside the container, so user-namespace remapping does not work with this scheme.

### Protocol

One connection carries one request and one reply ([src/codec/sandbox_wire.h](../src/codec/sandbox_wire.h)).

| Part | Format |
| --- | --- |
| Header | 12 bytes: `FSB1`, direction (0 request, 1 reply), code, two reserved zero bytes, body length as a 32-bit big-endian integer |
| Request code | 1 start, 2 status, 3 stop, 4 output, 5 extend, 6 remove, 7 features |
| Request body | For start, the job specification, at most 16 KiB. For status, stop and remove, the job ID, at most 48 bytes. For output and extend, the job ID, a space and a decimal number, at most 69 bytes. For features, the word `features` |
| Reply body | One JSON object, at most 8 KiB. A successful output reply is one JSON line of at most 255 bytes, a newline, and at most 64 KiB of raw output |

Codes 4 to 7 were added without a new magic value. A broker that does not know a code answers `bad_request`; ask for `features` first to learn what a broker supports and which limits its operator has set.

The client sends header and body, closes its sending side, reads the reply and requires the broker to close without further bytes. The whole exchange has one deadline of five seconds; interrupted and partial reads do not extend it. A wrong magic value, direction, reserved byte, code or length ends the exchange with an error.

Reply codes:

| Code | Name | Meaning |
| --- | --- | --- |
| 0 | `ok` | The request succeeded |
| 1 | `accepted` | A durable job record exists. The job is not necessarily running or successful |
| 2 | `not_found` | No such job, or the job belongs to another owner |
| 3 | `conflict` | The job ID exists with a different specification |
| 4 | `denied` | The caller is not authorized |
| 5 | `busy` | No capacity |
| 6 | `bad_request` | The request is invalid |
| 7 | `unavailable` | The broker cannot serve the request now |

### Using it correctly

- **Start is idempotent.** Repeating a start with the same job ID and the same specification returns the existing result. The same ID with another specification is a conflict. A finished job ID is never run again.
- **A lost reply is ambiguous.** The client does not retry. After a timeout the job may have been accepted. Send the same ID and specification again, or ask for the status. Do not invent a new ID.
- **Stop requests cancellation.** Poll the status until the job is in a final state before assuming that its resources are free.
- **Output is read from a position.** Start at 0 and continue from the `to` of each reply. `skipped` is the number of bytes that were dropped before `from`, which happens only to a job with rolling output that wrote faster than it was read. The output is complete when `state` is a final state and `to` equals `total`.
- **Extend is idempotent.** It takes the job's whole time limit in seconds, counted from the job's start, so a repeated request changes nothing. A limit cannot be shortened; a finished job answers `conflict`.
- **Remove deletes a finished job** with its output. After that the broker no longer knows the ID, and a start with it would run again. Remove a job only when nothing will retry its start.
- **Output is untrusted.** It is whatever the job wrote and may hold any byte.
- **Replies are sanitized.** Except for output, they contain job state and resource figures, not arguments, private paths or workload output.

## Calling an application

A job that was started with `httpEndpoint` listens on a Unix socket and has no network. On the host its socket is `apps/JOB_ID/http.sock` beside the broker's socket, in a directory that only root and the node's group can enter. The node is the only caller an application has.

`fortis::operations::sandbox::AppExchange` ([src/operations/sandbox_app.h](../src/operations/sandbox_app.h)) sends a request and returns what the application answers until it closes the connection, up to a limit, within one deadline.

The application is not trusted, and it owns the directory its socket is in. It can put a symbolic link there that points at another job's socket or at the broker. The client therefore:

1. opens the job's directory and the object named `http.sock` without following links;
2. requires a socket, owned by the same user as the directory, and that user to be neither root nor the node's own;
3. connects to the object it opened (through `/proc/self/fd`), not to the name, so that the name cannot be changed between the check and the connection.

What comes back is untrusted bytes. Parse it strictly, bound it, and never pass it on with the node's own authority: an answer shown in a browser must not be able to act as one of the node's pages.

## The sandbox service

The node offers time-limited sandbox access over HTTP. It is one of the node's services ([node-home.md](node-home.md#service-list)): on by default, switched with `--disable-service sandbox` or `FORTIS_NATIVE_SANDBOX_CANARY=0`, with a page at `/sandbox` that shows its traffic over the last 72 hours, and with its operations in the API reference. On a host without a sandbox broker it starts and answers `503`. Nobody can create a sandbox until the operator sets a grant token, and there is no payment yet.

A **sandbox** has an owner, an access deadline recorded as its paid-until time, and up to four applications. An **application** is one program in a sandbox. On the host it is one job, with an HTTP endpoint and no network. The host knows neither word; this service keeps them, and decides who may do what.

| Request | Who | Does |
| --- | --- | --- |
| `POST /api/v1/sandbox/sandboxes` with `{"owner": "LABEL", "seconds": N}` | Whoever sends `Authorization: Bearer GRANT_TOKEN` | Creates a sandbox. Answers its ID, its address and an owner token, which is shown this once |
| `GET /api/v1/sandbox/sandboxes/SANDBOX`, and the same at `GET /sandbox/SANDBOX` | Anyone | The sandbox page: owner, paid-until, and each application with its state, address, access rule, image and title |
| `PUT /api/v1/sandbox/sandboxes/SANDBOX/applications/APP?image=&access=&title=`, the program as the body | The owner (`Authorization: Bearer OWNER_TOKEN`) | Uploads the program and starts it. For an existing ID, the new job starts and its socket must accept a connection before the node switches over and retires the old job |
| `DELETE /api/v1/sandbox/sandboxes/SANDBOX/applications/APP` | The owner | Stops the application and removes it |
| `GET`, `POST`, `PUT`, `PATCH` and `DELETE` on `/sandbox/SANDBOX/APP` and every path below it | By the application's access rule | The application itself |
| `GET /sandbox` | Anyone | The service's page, with a chart of its traffic: the API above and every call to an application |
| `GET /sandbox.json` | Anyone | The host's report about its sandbox: limits, what is reserved, how many jobs are in each state. It names no job. `503` on a host that writes none |

A failed replacement leaves the old application selected. Uploads and deletes
within a sandbox are serialized, so concurrent uploads cannot exceed four
applications. The node records pending job cleanup in storage and retries it
after a broker outage or node restart.

| Setting | Meaning | Default |
| --- | --- | --- |
| `FORTIS_NATIVE_SANDBOX_CANARY` | `0` leaves the service out. The node executable sets it to `1` unless it is already set | on |
| `FORTIS_SANDBOX_GRANT_TOKEN` | 16 to 128 characters. A request that presents it may create a sandbox. It stands in for a payment until payments exist | unset: nobody can create one |
| `FORTIS_SANDBOX_SOCKET` | The broker's socket. Applications' sockets are in `apps/` beside it | `/run/fortis-sandbox/node.sock` |
| `FORTIS_SANDBOX_SPOOL` | Where the node leaves a program for the broker | `/var/lib/fortis-sandbox-spool` |

**IDs.** A sandbox ID is made by the node (`s-` and 20 hex digits). An application ID is the owner's: a lowercase letter, then lowercase letters, digits or `-`, at most 24 characters.

**The owner.** Only the SHA-256 of the owner token is stored. A request with another sandbox's token is not the owner.

**Access.** `access=public` (the default): anyone may call the application. `access=owner`: only a request with the owner token.

**The application is its own web server.** The node forwards every path below the application's address and the application routes it. It receives the path without the prefix, so a program rooted at `/` works unchanged:

| The caller sends | The application receives |
| --- | --- |
| `GET /sandbox/s-1/calc/sum?a=2&b=40` | `GET /sum?a=2&b=40` |
| `POST /sandbox/s-1/calc/upload` | `POST /upload`, with the body |

The node adds these headers, and no header of the caller's reaches the application:

| Header | Value |
| --- | --- |
| `Fortis-Prefix` | `/sandbox/SANDBOX/APP`, for an application that builds a link to itself |
| `Fortis-Sandbox`, `Fortis-App` | The IDs |
| `Fortis-Caller` | The owner's label when the request carried the owner token, otherwise `anonymous` |
| `Content-Type` | `application/json` when the request's body was JSON, otherwise `application/octet-stream` |

The application authenticates nobody. It can trust `Fortis-Caller` because its socket is reachable by the node alone.

**What comes back.** An application's answer is untrusted. The node accepts a status from 200 to 599 and a body of at most 512 KiB, within ten seconds; anything else is `502`. It sends the type as one of twelve known types or as plain bytes, never in the application's own words. It passes on a `Location` only when it points into the same application, with the prefix put back. It passes on no other header: an application cannot set a cookie. Every answer carries `Content-Security-Policy: sandbox`, so that a page served by an application runs in an origin of its own in a browser and cannot act as the node's pages.

**What an application gets.** One tier: 128 MiB of memory, 0.2 of a processor, no work disk, a program of at most 512 KiB, and the time left of the sandbox's paid time, at most an hour at a start. The default approved image is `native-v1`. The sandbox launches the executable at `/bundle` directly. Supply a compatible executable and provision the image before migrating existing workloads.

**Requests are answered by four worker threads**, not on the server's own: the broker and an application can take seconds. When all are busy the answer is `503 SANDBOX_BUSY`.

| Answer | Meaning |
| --- | --- |
| `401 SANDBOX_GRANT_REQUIRED`, `403 SANDBOX_GRANTS_DISABLED` | No valid grant token; no grant token is configured |
| `401 SANDBOX_OWNER_REQUIRED` | The request is not the owner's |
| `404 NO_SUCH_SANDBOX`, `404 NO_SUCH_APPLICATION` | Unknown ID, or one that is not a valid ID |
| `409 TOO_MANY_APPLICATIONS` | The sandbox already has four |
| `410 SANDBOX_EXPIRED` | The paid time is over |
| `502 APPLICATION_UNAVAILABLE`, `502 APPLICATION_ANSWER_INVALID` | The application did not answer in time, is not running, or answered something the node does not pass on |
| `503 SANDBOX_UNAVAILABLE`, `503 SANDBOX_BUSY` | The broker cannot be reached; no worker or no capacity is free |

What is missing before this can be offered for money: payment in place of the grant token, wallet-signed requests in place of the owner token, and more than one tier.

### C++ interface

`fortis::operations::sandbox::Request` ([src/operations/sandbox_socket.h](../src/operations/sandbox_socket.h)) performs one exchange and returns the reply code and the JSON payload. It borrows its inputs only for the duration of the call and owns the reply. It is synchronous and safe to call from several threads at once, because each call uses its own connection. It throws on authentication, transport and protocol failures.

## Tests

`build/sandbox_ipc_test` is part of `make test`. It covers the header encoding and its bounds for every operation, partial and interrupted I/O, moving a descriptor between owners, peer identity, the shared deadline with slow and short peers, refusal of trailing data and sending to a closed peer.

`build/sandbox_service_test` covers what the sandbox service accepts as an application's answer, and how it names jobs.

The tests that run real workloads against a broker and gVisor are in FortisNet Node OS. They include a user who rents two sandboxes from this node, uploads executable test applications and calls them by URL.
