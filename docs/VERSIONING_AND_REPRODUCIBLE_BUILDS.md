# Versioning and Reproducible Builds

This document defines the LibreGPU versioning policy, reproducible build workflow, and `linux-firmware` release checklist.

## Versioning Policy

The root [`VERSION`](../VERSION) file stores the release version in `MAJOR.MINOR.PATCH` format (SemVer).

- **MAJOR**: Breaking ABI change in the vendor-neutral `lgpu_abi.h` control plane.
- **MINOR**: Backward-compatible feature addition, new hardware target, or performance release.
- **PATCH**: Bug fix or clean-room regression fix with no ABI change.

### Embedded Firmware Versions

- **Vendor-neutral firmware** (`libregpu/libregpu_rogue_<bvnc>.bin`):
  `cb->fw_version` encodes `(MAJOR << 16) | (MINOR << 8) | PATCH`.
- **Vendor-compatible firmware** (`powervr/libregpu/rogue_<bvnc>_v1.fw`):
  The PowerVR v3 header keeps protocol version `v1.1` (`major = 1`, `minor = 1`) for upstream `powervr` driver compatibility, and encodes LibreGPU `VERSION` in `fw_version_build` as `MAJOR * 10000 + MINOR * 100 + PATCH` (for example `1.0.0` -> `10000`).

Git releases use annotated tags matching `VERSION`: `vMAJOR.MINOR.PATCH` (for example `v1.0.0`).

## Reproducible Builds

Both firmware Makefiles enforce deterministic output:

- `-fno-ident` removes compiler version strings from `.comment`.
- `-ffile-prefix-map=<repo>=.` removes absolute host paths.
- `-frandom-seed=libregpu` stabilizes internal symbol generation.
- `--build-id=none` removes non-deterministic linker build IDs.
- `LC_ALL=C`, `TZ=UTC`, and `SOURCE_DATE_EPOCH` normalize locale and time.

### Local Verification

Run the two-path, two-timestamp verification check:

```bash
make verify-repro
```

This builds both firmwares in two different temporary directories with different `SOURCE_DATE_EPOCH` values and asserts identical SHA-256 digests.

### Hermetic Container Build

Use [`Dockerfile.repro`](../Dockerfile.repro) to reproduce official release binaries with a pinned Debian toolchain:

```bash
docker build -f Dockerfile.repro -t libregpu-repro .
docker run --rm -v "$PWD:/src" -e SOURCE_DATE_EPOCH="$(git log -1 --format=%ct)" libregpu-repro
```

## Release & `linux-firmware` Submission Checklist

1. Bump [`VERSION`](../VERSION) and commit.
2. Run `make clean && make test && make verify-repro`.
3. Create an annotated tag: `git tag -s vX.Y.Z -m "LibreGPU vX.Y.Z"`.
4. Build the release bundle: `make dist`.
5. Inspect `dist/libregpu-X.Y.Z/{SHA256SUMS,BUILD_INFO.txt,WHENCE.snippet}`.
6. Copy `dist/libregpu-X.Y.Z/powervr/libregpu/rogue_<bvnc>_v1.fw` into your `linux-firmware` checkout, append `WHENCE.snippet` to `WHENCE`, run `./check_whence.py`, and commit with `git commit -s`.
