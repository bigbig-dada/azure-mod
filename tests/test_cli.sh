#!/usr/bin/env bash
set -euo pipefail

BIN="${1:-./build/apmod}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

mkdir -p "$TMP/ModA" "$TMP/DISABLED_ModB" "$TMP/中文角色_泳装"
printf '\xef\xbb\xbf[TextureOverrideChar]\r\nhash = 1A2B3C4D\r\nmatch_first_index = 0\r\n' > "$TMP/ModA/a.ini"
printf '[TextureOverrideChar]\nhash = 1a2b3c4d\nmatch_first_index = 0\n' > "$TMP/DISABLED_ModB/b.ini"
printf '[ShaderOverrideFX]\nhash = aabbccdd\n' > "$TMP/中文角色_泳装/fx.ini"

list_out="$("$BIN" "$TMP" list)"
grep -q '\[ON \] ModA' <<< "$list_out"
grep -q '\[OFF\] DISABLED_ModB' <<< "$list_out"
grep -q '\[ON \] 中文角色_泳装' <<< "$list_out"

"$BIN" "$TMP" check >/dev/null
"$BIN" "$TMP" enable ModB >/dev/null

if "$BIN" "$TMP" check > "$TMP/check.out"; then
  echo "FAIL: expected non-zero exit on conflict"
  exit 1
fi
grep -q '\[CONFLICT\] hash=1a2b3c4d' "$TMP/check.out"

"$BIN" "$TMP" disable ModB >/dev/null
"$BIN" "$TMP" check >/dev/null

echo "All CLI integration tests passed."
