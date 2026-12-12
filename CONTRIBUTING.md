# Contributing to IDR

Thanks for helping. IDR is a C systems project: a coordinator with a
write-ahead log, pull-based workers, an HMAC-authenticated TCP
protocol, and a small operations surface. Contributions of code,
tests, documentation, and bug reports are all welcome.

By participating you agree to the [Code of Conduct](CODE_OF_CONDUCT.md).

## Prerequisites

- Linux. CI covers Ubuntu 22.04 and 24.04; other distributions are
  welcome but may need small packaging adjustments.
- `gcc` or `clang`, `make`, `git`, and `python3`.
- Optional: `clang` plus libFuzzer for fuzzing, `gcovr` and
  `diff-cover` for coverage, `cppcheck`, `clang-tidy`, and
  `scan-build` for static analysis, Docker for the Compose demo.

No external C libraries are required in the default build. TLS is
optional and requires mbedTLS (`IDR_TLS=1`).

## Build and test

```bash
git clone https://github.com/pavankumargp6/intelligent-distributed-runtime.git
cd intelligent-distributed-runtime

make          # coordinator, worker, clients, idrctl, benchmark tools
make test     # unit tests plus end-to-end tests
```

`make test` starts real processes and binds loopback ports. Run it on
a machine where that is allowed; the suite cleans up its processes and
temporary files. If a test fails, its output names the test and the
temporary directory to inspect.

The full suite is expected to pass with both compilers:

```bash
make clean && make CC=gcc && make test CC=gcc
make clean && make CC=clang && make test CC=clang
```

Some test scripts invoke `gcc` directly for historical reasons. When
testing with clang locally, put a `gcc -> clang` shim first on `PATH`
or rely on the CI matrix, which does this for you.

## Sanitizers

Building the sanitizer binaries is not enough; run the suite under
them:

```bash
bash scripts/run_sanitizers.sh asan
bash scripts/run_sanitizers.sh ubsan
```

The script compiles the unit tests with the sanitizer, builds the
`build/asan` or `build/ubsan` binaries through `make`, runs a
coordinator/worker/submit/query smoke test, and fails on any sanitizer
report. Leak detection is off by default; set `DETECT_LEAKS=1` to
enable it.

## Coverage

```bash
python3 -m venv /tmp/idr-cov
/tmp/idr-cov/bin/pip install gcovr diff-cover
PATH=/tmp/idr-cov/bin:$PATH bash scripts/coverage.sh
```

The report is written to `build/coverage/coverage.xml`. To enforce the
diff-coverage gate locally:

```bash
PATH=/tmp/idr-cov/bin:$PATH bash scripts/coverage.sh --diff main
```

The gate fails when changed-line coverage is below
`DIFF_COVER_FAIL_UNDER` (default 70). New code should include tests;
raise the threshold only with measurements.

## Static analysis

CI runs three report-only jobs: `cppcheck`, `clang-tidy`, and
`scan-build`. Run the same tools locally when they are installed:

```bash
cppcheck --enable=warning,performance,portability --std=c11 \
  --inline-suppr --suppress=missingIncludeSystem -Isrc src

bear -- make
clang-tidy -p . --checks='-*,bugprone-*,clang-analyzer-*' src/*.c

scan-build --status-bugs -o scan-build-report make clean all
```

Report-only means a new warning does not block a pull request yet.
Please do not add new warnings, and fix existing ones when the change
is in code you already touch.

## Fuzzing

The libFuzzer harnesses live in `tests/fuzz/` and target the WAL
reader, the network framing layer, and the auth verifier:

```bash
bash scripts/fuzz_smoke.sh 60
```

This requires clang with libFuzzer. The nightly workflow runs each
target for longer and uploads any crash artifact. A crash is a bug:
include the artifact or the minimal input in the issue.

## Docker Compose demo

The demo builds the coordinator and two workers from source, starts a
dashboard, and uses secure mode:

```bash
export IDR_WORKER_SECRET=$(openssl rand -hex 32)
export IDR_CLIENT_SECRET=$(openssl rand -hex 32)
docker compose -f packaging/docker-compose.yml up --build
```

Open <http://localhost:8081> for the dashboard. See
[`docs/DEPLOYMENT.md`](docs/DEPLOYMENT.md) for production notes.

## Code style

- Match the surrounding code. Four-space indentation in C, braces on
  their own line, one statement per line, and lines under roughly 80
  columns.
- Keep allocations and error paths explicit. Check every `malloc`,
  `open`, `read`, and `write` that can fail.
- Use the existing logging helpers (`log_info`, `log_warn`,
  `log_error`) with stable event names. Do not log secrets or task
  payloads.
- Add a test for behavior changes. Prefer extending an existing test
  script or unit test over creating a new harness.
- Do not break the wire protocol without an ADR and a version note.
- Update `docs/` when behavior, configuration, or operations change.

## Commits and pull requests

1. Fork the repository and create a topic branch.
2. Keep commits focused and use the imperative mood, for example
   `fix: reject oversize frames before allocation`.
3. Run `make test` and the relevant sanitizer/coverage checks.
4. Open a pull request using the template. Describe the problem, the
   change, and the tests you ran.
5. Link the issue the pull request closes.

A maintainer reviews for correctness, failure behavior, tests, and
documentation. Small pull requests are easier to review and land.

## Good first issues

Issues labelled `good first issue` are scoped for a first contribution.
Documentation fixes, additional tests, and small hardening changes are
always useful. If you want to work on something not in the issue
tracker, open an issue first so we can agree on the approach.

## Reporting bugs and security issues

Use the bug report template for reproducible defects. For security
issues, do **not** open a public issue; follow
[`docs/SECURITY.md`](docs/SECURITY.md).
