## Summary

Describe the problem and the change in one or two sentences.

## What changed

- ...

## How it was tested

- [ ] `make test`
- [ ] `bash scripts/run_sanitizers.sh asan`
- [ ] `bash scripts/run_sanitizers.sh ubsan`
- [ ] `bash scripts/coverage.sh` (or `make coverage`)
- [ ] `bash scripts/fuzz_smoke.sh 60` (if a parser or protocol changed)
- [ ] Compose demo built and started (if packaging changed)

Include the commands and the relevant output. If a check was not run,
say why.

## Failure and compatibility notes

Does this change a wire format, WAL format, configuration default, CLI
flag, or on-disk layout? If yes, link the ADR or describe the
migration. If no, say so explicitly.

## Related issues

Closes #...

## Checklist

- [ ] I read [`CONTRIBUTING.md`](../CONTRIBUTING.md).
- [ ] I added or updated tests for the behavior I changed.
- [ ] I updated documentation for behavior, configuration, or operations.
- [ ] I did not include secrets, credentials, or private data.
- [ ] I agree to the [Code of Conduct](../CODE_OF_CONDUCT.md).
