#!/usr/bin/env bash
set -euo pipefail

BIN="${1:-./build/apmod}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

MODS="$TMP/Mods"
CACHE="$TMP/cache/apmod.cache"
CATALOG="$TMP/catalog.txt"

mkdir -p "$MODS/ModA/Textures" "$MODS/DISABLED_ModB" "$MODS/中文角色_泳装"
printf 'DDS' > "$MODS/ModA/Textures/body.dds"
printf '\xef\xbb\xbf[Constants]\r\nglobal persist $swapvar = 0\r\n[KeySwap]\r\nkey = K\r\ntype = cycle\r\n[TextureOverrideChar]\r\nhash = 1A2B3C4D\r\nmatch_first_index = 0\r\n[ResourceBody]\r\nfilename = Textures\\body.dds\r\n' > "$MODS/ModA/a.ini"
printf '[TextureOverrideChar]\nhash = 1a2b3c4d\nmatch_first_index = 0\n' > "$MODS/DISABLED_ModB/b.ini"
printf '[ShaderOverrideFX]\nhash = aabbccdd\n' > "$MODS/中文角色_泳装/fx.ini"
printf '# hash catalog\n1a2b3c4d | 今汐 | Body | Character\naabbccdd | 长离 | FX | Effect\n' > "$CATALOG"

list_out="$("$BIN" "$MODS" list)"
grep -q '\[ON \] ModA' <<< "$list_out"
grep -q '\[OFF\] DISABLED_ModB' <<< "$list_out"
grep -q '\[ON \] 中文角色_泳装' <<< "$list_out"

# Cold scan with catalog + cache
scan1="$("$BIN" "$MODS" scan --catalog "$CATALOG" --cache "$CACHE")"
grep -q '\[ON \]\[OK \] ModA.*target=今汐 (Character).*key=1 var=1' <<< "$scan1"
grep -q 'cache=hit:0/miss:3' <<< "$scan1"

# Warm scan reuses cache
scan2="$("$BIN" "$MODS" scan --catalog "$CATALOG" --cache "$CACHE")"
grep -q 'cache=hit:3/miss:0' <<< "$scan2"

# Inspect enabled mod and disabled mod by display_name
inspect_a="$("$BIN" "$MODS" inspect ModA --catalog "$CATALOG" --no-cache)"
grep -q 'Targets: 今汐 \[Character\]' <<< "$inspect_a"
grep -q '\[Resource\] ResourceBody -> Textures\\body.dds' <<< "$inspect_a"
grep -q '\[Key\] KeySwap key=K type=cycle' <<< "$inspect_a"
grep -q '\[Const\] \$swapvar = 0 (persist)' <<< "$inspect_a"

inspect_b="$("$BIN" "$MODS" inspect ModB --catalog "$CATALOG" --no-cache)"
grep -q 'Mod: DISABLED_ModB (OFF' <<< "$inspect_b"

# Doctor passes when healthy
"$BIN" "$MODS" doctor --catalog "$CATALOG" --no-cache >/dev/null

# Enable ModB -> triggers conflict on both check and doctor
"$BIN" "$MODS" check >/dev/null
"$BIN" "$MODS" enable ModB >/dev/null

if "$BIN" "$MODS" check > "$TMP/check.out"; then
  echo "FAIL: expected non-zero exit on conflict"
  exit 1
fi
grep -q '\[CONFLICT\] hash=1a2b3c4d' "$TMP/check.out"

if "$BIN" "$MODS" doctor --catalog "$CATALOG" --no-cache > "$TMP/doctor.out"; then
  echo "FAIL: expected non-zero exit from doctor on conflict"
  exit 1
fi
grep -q '\[ERROR\]\[hash_conflict\]' "$TMP/doctor.out"

"$BIN" "$MODS" disable ModB >/dev/null
"$BIN" "$MODS" check >/dev/null

# Missing resource triggers doctor error
mkdir -p "$MODS/BrokenMod"
printf '[TextureOverrideBroken]\nhash = 12345678\n[ResourceBad]\nfilename = missing.dds\n' > "$MODS/BrokenMod/bad.ini"
if "$BIN" "$MODS" doctor --no-cache > "$TMP/doctor_bad.out"; then
  echo "FAIL: expected non-zero exit from doctor on missing resource"
  exit 1
fi
grep -q '\[ERROR\]\[missing_resource\]' "$TMP/doctor_bad.out"

echo "All CLI integration tests passed."
