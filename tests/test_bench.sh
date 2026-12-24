#!/usr/bin/env bash
set -euo pipefail

BIN="${1:?expected path to apmod}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
export XDG_DATA_HOME="$TMP/data"
MODS="$TMP/Mods"

mkdir -p "$MODS/ModA" "$MODS/DISABLED_ModB"
printf 'ABC' > "$MODS/ModA/body.buf"
printf 'xy' > "$MODS/DISABLED_ModB/body.buf"
dd if=/dev/zero of="$MODS/ModA/shared.buf" bs=1048576 count=1 2>/dev/null
printf '[ResourceBody]\nfilename = body.buf\n[ResourceOne]\nfilename = shared.buf\n[ResourceTwo]\nfilename = shared.buf\n' > "$MODS/ModA/a.ini"
printf '[ResourceBody]\nfilename = body.buf\n' > "$MODS/DISABLED_ModB/b.ini"
printf '[TextureOverrideA]\nhash=1ABCD000\nmatch_first_index=0\n' >> "$MODS/ModA/a.ini"
printf '[TextureOverrideB]\nhash=1abcd000\nmatch_first_index=0\nmatch_index_count=12\n' >> "$MODS/DISABLED_ModB/b.ini"
printf '[TextureOverrideBad]\nhash=11112222\nmatch_first_index=$var\n[TextureOverrideEmpty]\nhash=11112222\nmatch_index_count=\n' >> "$MODS/ModA/a.ini"
printf '[TextureOverrideDynamic]\nhash=11112222\nif $var\nendif\n[ShaderOverrideIgnored]\nhash=11112222\n' >> "$MODS/ModA/a.ini"
printf '[TextureOverrideExtra]\nhash=11112222\nmatch_vertex_count=4\n[TextureOverrideHuge]\nhash=11112222\nmatch_index_count=4294967296\n' >> "$MODS/ModA/a.ini"
cp -R "$MODS" "$TMP/before"

# The repeated MiB fits only once. A, B, A touches sum to 132 + 241 + 132.
out="$("$BIN" "$MODS" bench ModA ModB --budget-mib 2 --iterations 3)"
grep -q '^Preload: unique_assets=3 unique_bytes=1048581 budget_mib=2 preload_ms=[0-9]' <<< "$out"
grep -Eq '^CPU selection\+touch: iterations=3 batch_max=64 p50_ns=[0-9.]+ p99_ns=[0-9.]+ max_ns=[0-9.]+ checksum=505$' <<< "$out"
partial="$("$BIN" "$MODS" bench ModA ModB --iterations 65)"
grep -q 'iterations=65 .*checksum=12068$' <<< "$partial"

defaults="$("$BIN" "$MODS" bench ModA ModB)"
grep -q 'budget_mib=512 ' <<< "$defaults"
grep -q 'iterations=10000 .*checksum=1865000$' <<< "$defaults"
"$BIN" "$MODS" bench ModA ModB --iterations 2 --budget-mib 16384 >/dev/null
"$BIN" "$MODS" bench ModA ModB --iterations 100000 >/dev/null

expect_error() {
  local expected=$1 rc=0
  shift
  "$BIN" "$MODS" bench "$@" > "$TMP/out" 2> "$TMP/err" || rc=$?
  if [[ $rc != "$expected" || ! -s "$TMP/err" ]]; then
    printf 'FAIL: bench %s: expected exit %s and stderr, got exit %s\n' "$*" "$expected" "$rc" >&2
    exit 1
  fi
}

expect_error 2 ModA
expect_error 2 ModA --dx12
expect_error 2 ModA ModB extra
expect_error 2 ModA ModB --unknown
expect_error 2 ModA ModB --draw 12345678 0
expect_error 2 ModA ModB --draw fffffffg 0 1
expect_error 2 ModA ModB --draw 12345678 -1 1
expect_error 2 ModA ModB --draw 12345678 0 4294967296
match="$("$BIN" "$MODS" bench ModA ModB --iterations 6 --draw 1abcd000 0 3 --draw 1ABCD000 0 12 --draw 11112222 0 12)"
grep -q '^CPU draw match: rules=2 skipped=6 warmup=3 iterations=6 .*hits=4 negative_hits=2 misses=0 candidates=0 selected_a=2 selected_b=2 unmatched=2$' <<< "$match"
expect_error 2 ModA ModB --warp
expect_error 2 ModA ModB --dx12 --dx12
expect_error 2 ModA ModB --dx12 --warp --warp
for flag in --iterations --budget-mib; do
  expect_error 2 ModA ModB "$flag"
  expect_error 2 ModA ModB "$flag" 2 "$flag" 3
  for value in '' 0 -2 +2 ' 2' '2 ' 2.5 2x 4294967298; do
    expect_error 2 ModA ModB "$flag" "$value"
  done
done
expect_error 2 ModA ModB --iterations 1
expect_error 2 ModA ModB --iterations 100001
expect_error 2 ModA ModB --budget-mib 16385

expect_error 1 ModA Missing
expect_error 1 ModA ModB --budget-mib 1
mv "$MODS/ModA/body.buf" "$TMP/body.buf"
expect_error 1 ModA ModB
mv "$TMP/body.buf" "$MODS/ModA/body.buf"

case "$(uname -s)" in
  CYGWIN*|MINGW*|MSYS*) ;;
  *)
    expect_error 1 ModA ModB --dx12
    grep -q -- '--dx12 is unsupported' "$TMP/err"
    expect_error 1 ModA ModB --dx12 --warp
    [[ ! -s "$TMP/out" ]]
    ;;
esac

diff -r "$TMP/before" "$MODS"
[[ ! -e "$XDG_DATA_HOME" ]]
printf 'All benchmark CLI tests passed.\n'
