#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Verify bit-for-bit reproducible builds across distinct paths and timestamps.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
TMP_BASE="$(mktemp -d)"
trap 'rm -rf "$TMP_BASE"' EXIT

DIR_A="$TMP_BASE/build-alpha-path"
DIR_B="$TMP_BASE/completely-different-build-beta-path"

mkdir -p "$DIR_A" "$DIR_B"
tar -C "$ROOT_DIR" --exclude='.git' --exclude='dist' --exclude='*.o' \
	--exclude='*.elf' --exclude='*.bin' --exclude='*.fw' -cf - . | tar -C "$DIR_A" -xf -
tar -C "$ROOT_DIR" --exclude='.git' --exclude='dist' --exclude='*.o' \
	--exclude='*.elf' --exclude='*.bin' --exclude='*.fw' -cf - . | tar -C "$DIR_B" -xf -

echo "[1/3] Building in $DIR_A (SOURCE_DATE_EPOCH=1700000000)..."
LC_ALL=C TZ=UTC SOURCE_DATE_EPOCH=1700000000 make -C "$DIR_A" clean firmware >/dev/null

echo "[2/3] Building in $DIR_B (SOURCE_DATE_EPOCH=1800000000)..."
LC_ALL=C TZ=UTC SOURCE_DATE_EPOCH=1800000000 make -C "$DIR_B" clean firmware >/dev/null

echo "[3/3] Comparing SHA-256 digests..."
ARTIFACTS=(
	"firmware/powervr/rogue_mips/build/libregpu_rogue_36.56.104.183.bin"
	"firmware/powervr/rogue_mips_compat/build/rogue_36.56.104.183_v1.fw"
)

FAIL=0
for rel in "${ARTIFACTS[@]}"; do
	hash_a="$(sha256sum "$DIR_A/$rel" | awk '{print $1}')"
	hash_b="$(sha256sum "$DIR_B/$rel" | awk '{print $1}')"
	if [ "$hash_a" != "$hash_b" ]; then
		echo "[FAIL] $rel differs:"
		echo "  A: $hash_a"
		echo "  B: $hash_b"
		FAIL=1
	else
		echo "[PASS] $rel  $hash_a"
	fi
done

exit "$FAIL"
