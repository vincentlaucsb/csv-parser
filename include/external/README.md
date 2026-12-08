# Vendored classify_scalar

`classify_scalar.hpp` is an unchanged copy of the upstream public header.
Do not patch it here. Follow the upstream
[vendoring guidance](https://github.com/vincentlaucsb/classify_scalar#maintaining-vendored-releases):
make and test the fix in `vincentlaucsb/classify_scalar`, run its
`python tools/version.py --patch` command, and review the upstream change.

Then sync an approved tag or commit from this repository's root:

```sh
python tools/sync_classify_scalar.py --ref <upstream-tag-or-commit>
python tools/sync_classify_scalar.py --check
```

The command resolves tags to a full commit, copies the header verbatim, and
records its version and SHA-256 in `classify_scalar.json`. CI compares both
the local checksum and the upstream bytes. `--check --offline` checks local
metadata without network access. `--source-repo <path>` reads committed bytes
from a local upstream clone instead of downloading them.

The **Sync classify_scalar** GitHub Actions workflow accepts the same ref and
opens an update PR without auto-merging. Enable **Allow GitHub Actions to create
and approve pull requests** in the repository's Actions settings. With the default
workflow token, GitHub may require **Approve workflows to run** on the resulting
PR. For checks that start automatically, optionally add a fine-grained bot token
as `VENDOR_SYNC_TOKEN`, scoped to this repository with Contents and Pull requests
write permissions. See [GitHub's workflow trigger rules](https://docs.github.com/en/actions/how-tos/write-workflows/choose-when-workflows-run/trigger-a-workflow).
No token is needed for the local sync command or the integrity check against
this public upstream repository.

The CMake build configures classify_scalar's floating-point conversion in
[`FloatBackend.cmake`](../../cmake/FloatBackend.cmake). By default it supplies
a fast_float adapter through `CLASSIFY_SCALAR_FLOAT_BACKEND_HEADER`.
With `CSV_USE_FAST_FLOAT=OFF`, it passes the compiler probe's result through
`CLASSIFY_SCALAR_USE_STD_FLOAT_FROM_CHARS`. The standalone distribution uses
classify_scalar's own standard-library detection and ASCII fallback.
