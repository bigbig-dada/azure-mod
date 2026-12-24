#!/usr/bin/env bash
set -euo pipefail

BIN="${1:-./build/apmod}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

export XDG_DATA_HOME="$TMP/data"
MODS="$TMP/Mods"
CACHE="$TMP/cache/apmod.cache"
CATALOG="$TMP/catalog.txt"

LOG="$TMP/游戏 Player.log"
printf 'Direct3D:\n    Version:  Direct3D 12.0 [level 11.1]\n' > "$LOG"
cp "$LOG" "$TMP/original.log"
[[ $("$BIN" "$LOG" check-dx12) == 'Unity: backend=D3D12 line=2' ]]
cmp "$LOG" "$TMP/original.log"
printf 'Direct3D:\n    Version:  Direct3D 11.0 [level 12.1]\n' >> "$LOG"
rc=0
"$BIN" "$LOG" check-dx12 > "$TMP/dx.out" 2> "$TMP/dx.err" || rc=$?
[[ $rc == 1 && $(<"$TMP/dx.out") == 'Unity: backend=D3D11 line=4' ]]
grep -q 'Direct3D 12 is not active' "$TMP/dx.err"
printf 'Initialize engine version: 6000.0\n-force-d3d12\n' >> "$LOG"
rc=0
"$BIN" "$LOG" check-dx12 2> "$TMP/dx.err" || rc=$?
[[ $rc == 1 ]]
grep -q 'cannot confirm' "$TMP/dx.err"
rc=0
"$BIN" "$LOG" check-dx12 --unknown 2>/dev/null || rc=$?
[[ $rc == 2 ]]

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

# Presets must survive separate invocations without writing into Mods.
"$BIN" "$MODS" preset save '日常 A' >/dev/null
"$BIN" "$MODS" disable ModA >/dev/null
"$BIN" "$MODS" enable ModB >/dev/null
"$BIN" "$MODS" preset save B >/dev/null
presets="$("$BIN" "$MODS" preset list)"
grep -qx '日常 A' <<< "$presets"
grep -qx 'B' <<< "$presets"
state=("$XDG_DATA_HOME"/apmod/*.presets)
cp "${state[0]}" "$TMP/saved"
plan="$("$BIN" "$MODS" preset apply '日常 A' --dry-run)"
grep -qx 'Dry run: 2 mod(s).' <<< "$plan"
cmp "${state[0]}" "$TMP/saved"
[[ -d "$MODS/DISABLED_ModA" && -d "$MODS/ModB" ]]
"$BIN" "$MODS" preset apply '日常 A' >/dev/null
[[ -f "$MODS/ModA/a.ini" && -f "$MODS/DISABLED_ModB/b.ini" ]]
"$BIN" "$MODS" check >/dev/null
"$BIN" "$MODS" preset undo --dry-run >/dev/null
[[ -d "$MODS/ModA" && -d "$MODS/DISABLED_ModB" ]]
"$BIN" "$MODS" preset undo >/dev/null
[[ -d "$MODS/DISABLED_ModA" && -d "$MODS/ModB" ]]
rc=0
"$BIN" "$MODS" preset apply '日常 A' --unknown 2>/dev/null || rc=$?
[[ $rc == 2 ]]
printf 'APMOD_PRESETS_V1\nP\tB\nM\t../outside\nEND\n' > "${state[0]}"
rc=0
"$BIN" "$MODS" preset apply B 2>/dev/null || rc=$?
[[ $rc == 1 && -d "$MODS/DISABLED_ModA" && -d "$MODS/ModB" ]]

# Disabling A breaks the source link for the second rename; A must roll back.
ROLLBACK="$TMP/Rollback"
mkdir -p "$ROLLBACK/DISABLED_A" "$ROLLBACK/B"
"$BIN" "$ROLLBACK" preset save swap >/dev/null
mv "$ROLLBACK/DISABLED_A" "$ROLLBACK/A"
mv "$ROLLBACK/B" "$TMP/original-B"
ln -s A "$ROLLBACK/DISABLED_B"
"$BIN" "$ROLLBACK" preset apply swap --dry-run >/dev/null
rc=0
"$BIN" "$ROLLBACK" preset apply swap 2>"$TMP/rollback.err" || rc=$?
[[ $rc == 1 && -d "$ROLLBACK/A" && -d "$ROLLBACK/DISABLED_B" ]]
grep -q 'mod not found: DISABLED_B' "$TMP/rollback.err"
"$BIN" "$ROLLBACK" preset apply swap --dry-run >/dev/null

# Missing resource triggers doctor error
mkdir -p "$MODS/BrokenMod"
printf '[TextureOverrideBroken]\nhash = 12345678\n[ResourceBad]\nfilename = missing.dds\n' > "$MODS/BrokenMod/bad.ini"
if "$BIN" "$MODS" doctor --no-cache > "$TMP/doctor_bad.out"; then
  echo "FAIL: expected non-zero exit from doctor on missing resource"
  exit 1
fi
grep -q '\[ERROR\]\[missing_resource\]' "$TMP/doctor_bad.out"

if [[ $(uname -s) == Linux ]]; then
  rc=0
  "$BIN" "$MODS" preview ModA ModB 2>"$TMP/preview.err" || rc=$?
  [[ $rc == 1 ]]
  grep -q 'requires Windows and Direct3D 12' "$TMP/preview.err"
fi

echo "All CLI integration tests passed."
