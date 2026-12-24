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
rc=0
"$BIN" "$LOG" launch-dx12 2> "$TMP/dx.err" || rc=$?
[[ $rc == 1 ]]
grep -q 'requires Windows' "$TMP/dx.err"
for timeout in 0 -1 601 1s 4294967296; do
  rc=0
  "$BIN" "$LOG" launch-dx12 --timeout "$timeout" 2>/dev/null || rc=$?
  [[ $rc == 2 ]]
done

LIB="$TMP/Empty library"
SOURCE="$TMP/Downloads/角色 A"
mkdir -p "$LIB" "$SOURCE/mesh"
printf '[ResourceBody]\nfilename=mesh\\body.buf\n' > "$SOURCE/mod.ini"
printf 'body\0mesh' > "$SOURCE/mesh/body.buf"
for cmd in install uninstall restore enable disable; do
  rc=0
  "$BIN" "$LIB" "$cmd" --dry-run 2>/dev/null || rc=$?
  [[ $rc == 2 ]]
  rc=0
  "$BIN" "$LIB" "$cmd" "$SOURCE" --invalid 2>/dev/null || rc=$?
  [[ $rc == 2 ]]
done
[[ $("$BIN" "$LIB" install "$SOURCE" --dry-run) == 'Dry run: Installed disabled: DISABLED_角色 A' ]]
[[ ! -e "$LIB/DISABLED_角色 A" && ! -e "$LIB/.apmod-install" ]]
"$BIN" "$LIB" install "$SOURCE" >/dev/null
"$BIN" "$LIB" enable '角色 A' --dry-run --check >/dev/null
[[ -d "$LIB/DISABLED_角色 A" ]]
"$BIN" "$LIB" enable '角色 A' --check >/dev/null
"$BIN" "$LIB" disable '角色 A' --dry-run >/dev/null
"$BIN" "$LIB" uninstall '角色 A' --dry-run >/dev/null
[[ -d "$LIB/角色 A" && ! -e "$LIB/.apmod-trash" ]]
"$BIN" "$LIB" uninstall '角色 A' >/dev/null
[[ $("$BIN" "$LIB" list) == 'Total: 0 (ON: 0, OFF: 0)' ]]
[[ $("$BIN" "$LIB" trash) == $'角色 A\nTotal: 1 removed mod(s).' ]]
"$BIN" "$LIB" restore '角色 A' --dry-run >/dev/null
[[ ! -e "$LIB/DISABLED_角色 A" ]]
"$BIN" "$LIB" restore '角色 A' >/dev/null
diff -r "$SOURCE" "$LIB/DISABLED_角色 A"
[[ $("$BIN" "$LIB" trash) == 'Total: 0 removed mod(s).' ]]
: > "$LIB/DISABLED_角色 A/mesh/body.buf"
rc=0
"$BIN" "$LIB" enable '角色 A' --check 2>"$TMP/empty.err" || rc=$?
[[ $rc == 1 && -d "$LIB/DISABLED_角色 A" ]]
grep -q 'empty resource' "$TMP/empty.err"
rc=0
"$BIN" "$LIB" doctor --no-cache >"$TMP/empty.out" || rc=$?
[[ $rc == 1 ]]
grep -q '\[ERROR\]\[empty_resource\]' "$TMP/empty.out"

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

# Only known index files outside the library may be replaced.
cp "$CATALOG" "$TMP/catalog.orig"
ln -s "$CACHE" "$TMP/alias.cache"
ln -s "$MODS" "$TMP/alias-mods"
for file in "$CATALOG" "$TMP/alias.cache" "$TMP/alias-mods/nested/index" "$MODS/new.cache"; do
  result=$("$BIN" "$MODS" scan --cache "$file" 2>"$TMP/cache.err")
  grep -q 'cache=hit:0/miss:3' <<< "$result"
  grep -q 'cache not updated' "$TMP/cache.err"
done
cmp "$CATALOG" "$TMP/catalog.orig"
[[ -L "$TMP/alias.cache" && ! -e "$MODS/nested" && ! -e "$MODS/new.cache" ]]
printf 'APMOD_INDEX_V2\n' > "$TMP/old.cache"
ln -s "$CATALOG" "$TMP/old.cache.tmp"
"$BIN" "$MODS" doctor --cache "$TMP/old.cache" >/dev/null
cmp "$CATALOG" "$TMP/catalog.orig"
[[ -L "$TMP/old.cache.tmp" ]]
result=$("$BIN" "$MODS" scan --cache "$TMP/old.cache")
grep -q 'cache=hit:3/miss:0' <<< "$result"
bad_cache_args() {
  local rc=0
  "$BIN" "$MODS" scan "$@" 2>/dev/null || rc=$?
  [[ $rc == 2 ]]
}
bad_cache_args --cache --no-cache
bad_cache_args --cache "$CACHE" --cache "$TMP/other.cache"
bad_cache_args --no-cache --no-cache
bad_cache_args --cache ''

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

# Checked activation rejects a conflicting selection without changing the folders.
"$BIN" "$MODS" check >/dev/null
for flag in '' '--dry-run'; do
  rc=0
  "$BIN" "$MODS" enable ModB --check $flag 2>"$TMP/enable.err" || rc=$?
  [[ $rc == 1 && -d "$MODS/DISABLED_ModB" ]]
  grep -q 'hash conflict 1a2b3c4d' "$TMP/enable.err"
done
rc=0
"$BIN" "$MODS" enable ModB --check --check 2>/dev/null || rc=$?
[[ $rc == 2 ]]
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
BACKUP="$TMP/备份 01.apbak"
"$BIN" "$MODS" preset backup "$BACKUP" >/dev/null
cp "$BACKUP" "$TMP/broken.apbak"
printf x >> "$TMP/broken.apbak"
rc=0
"$BIN" "$MODS" preset restore "$TMP/broken.apbak" --replace 2>"$TMP/snapshot.err" || rc=$?
[[ $rc == 1 ]]
grep -q 'checksum mismatch' "$TMP/snapshot.err"
cp "${state[0]}" "$TMP/before-restore"
for record in $'M\t../outside' $'M\tA\nM\tDISABLED_A' $'U\tOld\tDISABLED_Old'; do
  printf 'APMOD_PRESETS_V1\nP\tBad\n%s\nEND\n' "$record" > "$TMP/body"
  read -r digest _ < <(sha256sum "$TMP/body")
  printf 'APMOD_PRESET_BACKUP_V1\t%s\n' "$digest" > "$TMP/invalid.apbak"
  cat "$TMP/body" >> "$TMP/invalid.apbak"
  rc=0
  "$BIN" "$MODS" preset restore "$TMP/invalid.apbak" --replace 2>"$TMP/invalid.err" || rc=$?
  [[ $rc == 1 ]]
  grep -q 'invalid preset backup' "$TMP/invalid.err"
  cmp "${state[0]}" "$TMP/before-restore"
done
rc=0
"$BIN" "$MODS" preset restore "$BACKUP" --replace --replace 2>/dev/null || rc=$?
[[ $rc == 2 ]]
printf 'APMOD_PRESETS_V1\nP\tB\nM\t../outside\nEND\n' > "${state[0]}"
rc=0
"$BIN" "$MODS" preset apply B 2>/dev/null || rc=$?
[[ $rc == 1 && -d "$MODS/DISABLED_ModA" && -d "$MODS/ModB" ]]

cp "${state[0]}" "$TMP/damaged"
rc=0
"$BIN" "$MODS" preset restore "$BACKUP" 2>/dev/null || rc=$?
[[ $rc == 1 ]]
recovery="$("$BIN" "$MODS" preset restore "$BACKUP" --replace --dry-run)"
grep -q 'KEEP DAMAGED' <<< "$recovery"
[[ ! -e "${state[0]}.damaged" ]]
cmp "$TMP/damaged" "${state[0]}"
"$BIN" "$MODS" preset restore "$BACKUP" --replace >/dev/null
cmp "$TMP/damaged" "${state[0]}.damaged"
[[ $("$BIN" "$MODS" preset list) == "$presets" ]]
[[ -d "$MODS/DISABLED_ModA" && -d "$MODS/ModB" ]]

BASELINE="$TMP/校验.apcheck"
"$BIN" "$MODS" integrity save "$BASELINE" >/dev/null
read -r digest _ < <(sha256sum "$MODS/DISABLED_ModA/Textures/body.dds")
grep -Fxq "$digest"$'\tModA/Textures/body.dds' "$BASELINE"
cp "$BASELINE" "$TMP/original.apcheck"
rc=0
"$BIN" "$MODS" integrity save "$BASELINE" 2>/dev/null || rc=$?
[[ $rc == 1 ]]
"$BIN" "$MODS" disable ModB >/dev/null
"$BIN" "$MODS" integrity check "$BASELINE" >/dev/null
printf 'ABC' > "$MODS/DISABLED_ModA/Textures/body.dds"
mv "$MODS/DISABLED_ModB/b.ini" "$MODS/DISABLED_ModB/c.ini"
rc=0
"$BIN" "$MODS" integrity check "$BASELINE" >"$TMP/diff.out" || rc=$?
[[ $rc == 1 ]]
grep -Fxq '[MODIFIED] ModA/Textures/body.dds' "$TMP/diff.out"
grep -Fxq '[ADDED] ModB/c.ini' "$TMP/diff.out"
grep -Fxq '[MISSING] ModB/b.ini' "$TMP/diff.out"
grep -Fxq 'Integrity: files=4 added=1 modified=1 missing=1' "$TMP/diff.out"
cmp "$BASELINE" "$TMP/original.apcheck"
rc=0
"$BIN" "$MODS" integrity check "$BASELINE" --extra 2>/dev/null || rc=$?
[[ $rc == 2 ]]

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
