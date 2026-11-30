#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Package reproducible LibreGPU firmware release artifacts and linux-firmware WHENCE snippet.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT_DIR/VERSION")"
GIT_REV="$(git -C "$ROOT_DIR" rev-parse --short=12 HEAD 2>/dev/null || echo unknown)"
GIT_TAG="$(git -C "$ROOT_DIR" describe --tags --exact-match 2>/dev/null || echo "v${VERSION}-dev+${GIT_REV}")"
EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT_DIR" log -1 --format=%ct 2>/dev/null || echo 0)}"
OUT_DIR="$ROOT_DIR/dist/libregpu-${VERSION}"

export LC_ALL=C TZ=UTC SOURCE_DATE_EPOCH="$EPOCH"

make -C "$ROOT_DIR" clean firmware

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/powervr/libregpu" "$OUT_DIR/libregpu"

cp "$ROOT_DIR/firmware/powervr/rogue_mips_compat/build/rogue_36.56.104.183_v1.fw" \
   "$OUT_DIR/powervr/libregpu/rogue_36.56.104.183_v1.fw"
cp "$ROOT_DIR/firmware/powervr/rogue_mips/build/libregpu_rogue_36.56.104.183.bin" \
   "$OUT_DIR/libregpu/libregpu_rogue_36.56.104.183.bin"

(
	cd "$OUT_DIR"
	sha256sum \
		powervr/libregpu/rogue_36.56.104.183_v1.fw \
		libregpu/libregpu_rogue_36.56.104.183.bin \
		> SHA256SUMS
)

cat > "$OUT_DIR/BUILD_INFO.txt" <<EOF
LibreGPU Release: ${VERSION}
Git Ref:          ${GIT_TAG} (${GIT_REV})
SOURCE_DATE_EPOCH: ${EPOCH}
Compiler:         $(mipsel-linux-gnu-gcc --version | head -n 1)
Linker:           $(mipsel-linux-gnu-ld --version | head -n 1)
Python:           $(python3 --version)
EOF

cat > "$OUT_DIR/WHENCE.snippet" <<EOF
--------------------------------------------------------------------------

Driver: powervr - Imagination PowerVR Rogue (LibreGPU open-source firmware)

File: powervr/libregpu/rogue_36.56.104.183_v1.fw
Version: 1.1 (LibreGPU ${VERSION})

License: GPL-3.0-or-later
Source: https://github.com/LibreGPU/libregpu (${GIT_TAG}, commit ${GIT_REV})

--------------------------------------------------------------------------
EOF

echo "Release staged in $OUT_DIR"
cat "$OUT_DIR/SHA256SUMS"
