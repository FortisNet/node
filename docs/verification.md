# C++ verification

This document describes `make verify`, the gate that every change must pass
before review: its stages, its reports, how to run one stage, and what the
gate does not cover. Contributors and reviewers need it.

## Running the gate

From the repository root:

```sh
make verify
```

Docker must be running. The first run builds the tool image described by
`Dockerfile.verify`; its tag includes the Dockerfile hash. The image supplies
Clang 18, GCC 13, Cppcheck and the lint tools (on macOS, `/usr/bin/gcc` is
Clang, so the host cannot stand in for GCC). Generators and tests are Python
and use only its standard library.

`scripts/verify.py` orchestrates the build and the tests. It is not linked
into the server and is not part of a release.

For a quicker check, `make lean-verify` runs only the Clang build (warnings
as errors, plus the production-binary check) and the lint stage, and writes
`build-verify/report-lean.json`. It skips the Clang analyzer, GCC, Cppcheck
and the unit and integration suites. A passing report with unchanged inputs
from either command qualifies `make native-release`. Run the full gate when a
change needs its tests or analyzers.

## Focused developer checks

For everyday changes, choose a small check before running the release gate.
These commands use the same Docker tool image and reuse previously compiled
Clang objects. Release packaging still uses a report from the full or lean gate.

| Command | Use it for |
| --- | --- |
| `make dev-check AREA=docs` | Generator checks for OpenAPI, docs routes, the home page and assets. |
| `make dev-check AREA=routes` | The operations page and API integration tests. |
| `make dev-check AREA=runtime` | HTTP reply handling and incoming HTTPS, including asynchronous handoff. |
| `make dev-check AREA=preview PORT=18788` | A disposable Docker node at a local HTTP URL. Omit `PORT` to use a free port. Press Ctrl-C to stop. |
| `make dev-check AREA=browser` | The headless Chrome smoke. Install Chrome and Node.js 22 or newer locally, or set `CHROME_BIN` to the Chrome executable. |

The direct HTTP preview is useful for UI review. It starts with an empty
database and disables external DNS lookups. For node installation, the
sandbox, and signed updates, use the
Node OS [Docker lab](https://github.com/FortisNet/node-os/blob/main/docs/manual-node-debug-test.md#quick-docker-lab).

## C++ test coverage

```sh
make lint-coverage      # native unit tests
make lint-coverage-all  # native unit tests and selected integration replays
```

Install Clang and matching `llvm-profdata` and `llvm-cov` tools. On macOS,
the command uses the selected Xcode toolchain. On Linux it prefers the
versioned LLVM 18 tools when available. It builds and runs the same native
C++ tests as the unit stage of `make verify`, using an isolated instrumented
build. Use `make lint-coverage COVERAGE_JOBS=4` to limit parallel jobs.

Both targets write a unit report to `build-lint-coverage/report.txt` and a
machine-readable `summary.json` alongside it. The combined target adds the
same two files under `build-lint-coverage/integration/` and
`build-lint-coverage/combined/`. Its integration stage runs
`test-current-contracts` and focused KV compaction, wallet sync, durable AI, token history, price discovery,
provider, and cross-chain replays listed in `test-coverage-integrations` in the
Makefile. The selected token history groups exercise seeded history and
retention, quotas, and attestation. The normal `make test` recipe still runs
the complete token history replay, including the long provider and concurrency
groups.

All three reports measure the same native production code under `src/`.
Coverage includes lines, functions, regions, and branches. LLVM credits hits
that match the production coverage map, including startup coverage from replays
that launch the production executable. The combined report merges execution
profiles, counting each covered line or branch once regardless of which suite
exercised it. Child processes must exit in a way that lets LLVM write their
profiles for those executions to contribute coverage.

There is no minimum coverage threshold. A build or test failure exits with
an error. Logs are under `build-lint-coverage/` and
`build-lint-coverage/logs/`.

The device enrollment test verifies that an authenticated request proceeds
when the quota counter reports an error and receives the route cost and full
remaining allowance headers. It separately checks that unavailable
authentication storage returns HTTP 500. The wallet replays check HTTP 429 at
the quota boundary. [Device quota counter failures](compat-decisions.md#device-quota-counter-failures)

## Pull request lint

Every pull request that is opened, reopened, or updated runs the
**Docker lint** check. GitHub checks out the proposed merge with the target
branch and runs the strict lint stage in the same Docker tool image used by
`make verify`. The job checks the whole source tree and runs the tool,
generated-file, and boundary checks listed below.

The **Native HTTP and TLS tests** job builds the node and runs the HTTP
reply and incoming HTTPS handoff tests using `make dev-check AREA=runtime`.
These checks and the browser smoke check also run for GitHub merge queues.

The **Mobile browser smoke** job checks the service and reference dialogs
at 320 pixels, focus restoration after Escape, the 15-minute traffic view,
and a real public read through the API explorer.

PRs that change the host interface, native packaging or API contract also
run **Node OS compatibility**. This builds the candidate and installs it on
the published Node OS image using a temporary signing key confined to the
lab. The job reports the tested image digest and both source commits. When
the executable differs from the bundled version, it also tests automatic
rollback, retained writes, and the next signed update check.

To reproduce it on your own checkout, start Docker and run:

```sh
python3 scripts/verify.py --stage lint
```

See `build-verify/logs/lint.log` for details and
`build-verify/report-lint.json` for the result. Continue to run
`make verify` for the full compiler, analyzer and test gate.

After GitHub records the first run, add **Native HTTP and TLS tests**
alongside **Docker lint** as a required status check. Require at
least one approving review and dismiss stale approvals when new commits
are pushed. Apply the same requirements to `develop` when using it to
collect changes before promotion to `main`.

## GitHub security checks

CodeQL scans the native C and C++ build, Python tooling and GitHub Actions
workflows. It runs for pull requests, pushes to `main` and `develop`,
merge queues, and weekly. Review findings under **Security → Code scanning**.

OpenSSF Scorecard measures repository practices such as dependency
pinning, workflow permissions and branch protection. It runs on pushes
to `main`, on branch protection events and weekly. It publishes its
results to Scorecard and to GitHub code scanning. The README badge will
show the score after the first published run.
[FortisNet/node Scorecard](https://scorecard.dev/viewer/?uri=github.com/FortisNet/node)

To let Scorecard inspect classic GitHub branch protection, set the
`SCORECARD_TOKEN` Actions secret to a fine-grained token scoped to
`FortisNet/node` with read-only Administration access. The workflow uses
the built-in token when the secret is absent.
[OpenSSF token setup](https://github.com/ossf/scorecard-action/blob/main/docs/authentication/fine-grained-auth-token.md)

Dependabot proposes updates for GitHub Actions and Docker base images.
Review pinned revisions and image digests before merging.

### Replay the DashPay proof corpus

The C++ proof test runs all 137 checked-in cases, including 29 successful
verifications. It checks the owner, document ID, proof root, block height,
and timestamp against the recorded expectations for successful cases.

```sh
make build/dashpay_proof_test
./build/dashpay_proof_test tests/corpus/dashpay_proof_corpus.json
```

The corpus preserves the original Dash Platform v4.1.1 reference results.
The C++ proof test replays the fixtures directly.

## Stages

Before it freezes the source inputs, the verifier runs the checksum-checked
BLS assembly bootstrap (`scripts/fetch-blst-assembly.sh`). The generated
vendor sources are then part of the input snapshot, so a fresh clone obeys
the same unchanged-input rule as a warm checkout. A bootstrap failure blocks
all builds and tests; `bootstrap.log` and the report record its result.

The command then runs seven stages:

1. **clang-build.** Compile the server and the test prerequisites with
   Clang/libc++, with warnings as errors, and check the production binary.
2. **clang-analyzer.** Run the Clang Static Analyzer on the project
   translation units, including test-specific defines. Analysis runs even
   when objects are current.
3. **gcc-build.** Compile the same prerequisites with GCC/libstdc++, with
   warnings as errors.
4. **lint.** Run the tests of the verification tools, the generator and
   boundary checks (`check-network-catalog`, `check-api-docs`,
   `check-redaction-tables`, `check-layers`,
   `check-cpp-contracts`) and strict clang-tidy over all of `src/` and
   `tests/` (`lint-all`).
5. **cppcheck.** Run Cppcheck with compiler-derived flags, with errors,
   warnings, performance and portability checks enabled.
6. **unit-tests.** Run every `./build/...` command of the Makefile test
   recipe against **both** compiler builds. A failed build blocks its unit
   tests.
7. **integration-tests.** Run the replays of the `test-current-contracts`
   target against the Clang build. First the node's own rules for JSON
   and protobuf numbers, the market view and URL parsing, against the
   answers pinned in `tests/corpus`, and the checks of the error page and
   the network catalog generator. Then the HTTP/TLS replays: public error
   persistence, operations and status routes, durable asynchronous AI,
   native, contract and Robinhood prices, the price fallback warmer,
   Ethereum balance evidence, incoming HTTPS and anonymous OHLC back-pressure.
   A failed Clang build blocks these tests.

Both compilers use `-Wall -Wextra -Wpedantic -Werror -Wformat=2 -Wundef
-Wcast-align`; C++ also uses `-Woverloaded-virtual -Wnon-virtual-dtor`.
Exceptions are enabled and RTTI is disabled.

Every selected stage runs even if another fails. The command returns nonzero
for findings, build errors, tool failures or failed tests. It does not accept
known failures through a baseline, and it ignores the advisory lint mode.
Review every failed stage.

## Reports and individual stages

Compiler outputs are isolated under `build-verify/clang` and
`build-verify/gcc`. The normal `build/`, the sanitizer builds and persistent
data are not touched.

| File under `build-verify/` | Content |
| --- | --- |
| `report.json` | Stage results, tool versions and input hashes |
| `logs/` | Compiler, Cppcheck and lint output, analyzer results, one log per unit command |
| `unit-results.json` | Every unit command and its exit status |
| `integration-results.json` | The HTTP/TLS replay commands and their outcomes |

The report records a hash of every input: the sources, tests, scripts,
schemas, vendored code and the build and tool definitions. If a source or
tool changes during the run, the gate fails; the report lists the added,
removed and modified paths. All stages passing does not override a failed
unchanged-input check. A second verification command started while one is
running is rejected, because both would share the isolated build directories
and reports. A change of compiler image or version invalidates that
compiler's cached objects, even if the executable name stays the same.

To run one stage:

```sh
make cppcheck
python3 scripts/verify.py --stage clang-analyzer --jobs 4
python3 scripts/verify.py --stage gcc-build --jobs 4
```

An individual stage writes `build-verify/report-STAGE.json`. It does not turn
an earlier full report into a successful run.

Each unit command has a ten-minute deadline, and each replay a three-minute
deadline. A timeout is a failed test.

`scripts/verify_ci.py` merges the reports of stage groups that were run
separately (`native`, `clang-analyzer`, `lint`, `cppcheck`) into one
`report.json`. It rejects missing or duplicate groups, incomplete or failed
stages, a dirty or wrong commit, and source or tool snapshots that differ
between the groups. The GitHub pull request workflows run focused checks.
Use this script when running the full gate across separate machines.

## Scope of the analyzers

Cppcheck and the analyzer exclude vendored and generated translation units.
Declarations in project headers that those units include are still analyzed.
Cppcheck's suppressions are documented in `.cppcheck-suppressions`.

The analyzer honors a `NOLINT(clang-analyzer-CHECK)` comment that names the
check, on the exact line of the diagnostic. It records those findings under
`explicitly_suppressed` in its JSON result. Cppcheck excludes
`assertWithSideEffect` in test fixtures: those assertions run the operation
under test on purpose, and the gate rejects `NDEBUG` configurations. There is
no general baseline for production warnings or known failures. The
intentional exceptions are listed in
[static-analysis-limitations.md](static-analysis-limitations.md).

## What the gate does not cover

The gate runs the unit commands and the `test-current-contracts` replays. It
does not run:

- the other Python replays of `make test`;
- the sanitizer builds (see [sanitizers.md](sanitizers.md));
- a release build or a test of the packaged executable.

A passing gate is therefore not proof that a release works on a host. Run the
module's replays when a change touches its routes, and the sanitizer targets
when it touches ownership or threading.

## Release build

`make native-release VERSION=...` builds the static musl executable for
x86-64 and ARM64 with `scripts/build-native-release.sh`. It requires a
complete, passing `make verify` or `make lean-verify` report whose input
hashes match the checkout. The tool-test part of the lint stage
(`make verify-tool-tests`) covers the release and hardening scripts
(`tests/native_release_test.py`, `tests/native_hardening_test.py`) and runs
ShellCheck on the release shell scripts. See
[native-runtime.md](native-runtime.md) for the runtime, and
[FortisNet Node OS](https://github.com/FortisNet/node-os) for how a release
is installed and updated on a host.

## Load tests must match the deployed flags

`tests/portfolio_load_test.py` measures price delivery for many simulated
users. Run it against a node that has the same price flags as the deployment
it stands for. A node that runs with `FORTIS_SPLIT_PRICE_STORE=1` must be
tested with that flag, together with `FORTIS_NATIVE_PRICE_ROUTE_CANARY=1` and
`FORTIS_PRICE_SNAPSHOT_ENABLED=1`:

- The split-store path tracks the requested contracts and starts proactive
  refreshes.
- Without it, on-demand spot entries expire after 30 seconds, and
  stale-while-revalidate can correctly return a quote marked stale at the
  next burst.
- The snapshot flag alone warms the six core assets, not that contract set.

When a run fails for this reason, record both the measured stale result and
the configuration mismatch.

A representative run uses `--users 100 --mode mixed --require-snapshot
--warmup --rounds 3 --interval 30`. A target that is not on loopback needs
`--allow-remote`. The explicit warmup is outside the measured opens. Stale,
missing, invalid and incomplete measured quotes are failures. Do not disable
freshness checks, extend TTLs or shorten the interval to turn a failed result
into a pass. Enrollment is quota-limited on purpose: keep the setup attempts
that received 429 in the record, and revoke all test devices afterwards. Keep
mounted data and credentials private.
