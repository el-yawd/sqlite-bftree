#!/bin/sh
# Build every system-under-test from ONE amalgamation.
#
# The BF code is inlined into sqlite3.c and whole-file guarded by macros, so a
# single generated sqlite3.c compiles into every variant just by changing -D
# flags.  That matters: it means "bf" and "stock" differ ONLY in those flags,
# not in compiler version, optimisation level, or amalgamation vintage.  Any
# other arrangement leaves a way for a measured difference to be an artefact.
#
# Variants:
#   stock         -DSQLITE_OMIT_BF_CACHE          upstream SQLite, no BF at all
#   bf            Phase 2 default                 read cache + write-back WAL
#   bf_off        BF compiled in, PRAGMA off      isolates fork overhead from
#                                                 the feature (run with
#                                                 --bf-cache off)
#   bf_ro         no SQLITE_BF_INSERT_BUFFERING   Phase 1: read cache only
#   bf_nomerge    -DSQLITE_BF_NO_MERGE_SCAN       ablations
#   bf_nowbdel    -DSQLITE_BF_NO_WRITEBACK_DELETE
#   bf_noshortcut -DSQLITE_BF_NO_DESCENT_SHORTCUT
#   bf_nocompact  -DSQLITE_BF_NO_MINIPAGE_COMPACT
#   stock_bc      -DSQLITE_OMIT_BF_CACHE, BEGIN CONCURRENT compiled in
#   bf_bc         Phase 2 default, BEGIN CONCURRENT compiled in
#
# BEGIN CONCURRENT (upstream branch, merged 2026-10-13, 78a63a25a): every SUT
# except *_bc is built with -DSQLITE_OMIT_CONCURRENT ($PLAIN), so the plain
# comparison is stock-vs-bf exactly as before the merge, and the concurrent one
# is stock_bc-vs-bf_bc.  Both pairs come from the one amalgamation.
#   bf_noshed     -DSQLITE_BF_NO_UPGRADE_SHED     upgrades keep cold records (pre-2026-10-06)
#   bf_nofull     -DSQLITE_BF_NO_FULL_PAGE        M2: no full-page (BF_LOC_FULL) copies
#   bf_noscan     -DSQLITE_BF_NO_SCAN_PROMOTION   M3: scans promote records at the read rate
#   bf_nodirtycoa -DSQLITE_BF_NO_DIRTY_COA        item 4c: second chance for clean pages only
#   bf_nolbref    -DSQLITE_BF_NO_LOWER_BOUND_REF  item 4b: a miss does not mark its lower bound
#   bf_nocap      -DSQLITE_BF_NO_MINI_CAP         M5: mini-pages may grow to 4096 (pre-2026-10-07)
#   bf_fullinval  -DSQLITE_BF_NO_INCR_INVALIDATE  a foreign commit rebuilds the whole record cache (pre-2026-10-12)
#   bf_cap1k      -DBF_MAX_MINI_GROW=1024         mini-page cap 1024 (the reference's max_mini_page_size, default
#                                                 2048): warm leaves go full earlier -- X1's static baseline
#
# Usage:
#   sh bench/harness/build_suts.sh            # core variants (stock, bf, bf_ro)
#   sh bench/harness/build_suts.sh --all      # + every ablation
#   sh bench/harness/build_suts.sh --profile  # + -g -fno-omit-frame-pointer
#   sh bench/harness/build_suts.sh --pre REV  # + bf_pre from another revision
#
# --pre REV builds an EXTRA SUT named "bf_pre" from a second amalgamation
# generated in a throw-away git worktree at REV (default HEAD), using this
# harness's bfbench.c and the identical COMMON flags.  That is the only way to
# A/B our own src/ changes: build_suts.sh otherwise builds every SUT from ONE
# amalgamation, which pins them all to the current working tree.  Cross-campaign
# throughput comparisons in this repo have spread up to 23%, so "before" has to
# be a SUT inside the same run, not an older results directory.
set -e
cd "$(dirname "$0")"
HARNESS=$(pwd)
ROOT=$(cd ../.. && pwd)
BUILD="$ROOT/build"
OUT="$HARNESS/bin"

ALL=0; PROFILE=""; PRE=""
while [ $# -gt 0 ]; do
  case "$1" in
    --all) ALL=1 ;;
    --profile) PROFILE="-g -fno-omit-frame-pointer" ;;
    --pre) PRE=${2:-HEAD}; [ -n "${2:-}" ] && shift ;;
    --pre=*) PRE=${1#--pre=} ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
  shift
done

mkdir -p "$OUT"

# ---- 1. regenerate the amalgamation from src/ -------------------------------
echo "==> regenerating amalgamation"
( cd "$BUILD" && make -s sqlite3.c >/dev/null 2>&1 || make sqlite3.c )
[ -f "$BUILD/sqlite3.c" ] || { echo "no $BUILD/sqlite3.c" >&2; exit 1; }

# ---- 2. common flags --------------------------------------------------------
# Identical for every variant.  THREADSAFE=1 matches the project's normal build
# (the benchmark is single-threaded by design -- single-writer is a documented
# non-transfer -- but we do not want to measure a binary nobody else tests).
CC=${CC:-cc}
COMMON="-O2 $PROFILE -DSQLITE_THREADSAFE=1 -DSQLITE_DQS=0 \
 -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_DEFAULT_MEMSTATUS=1 \
 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_DEPRECATED \
 -I$BUILD -I$ROOT/src"
LIBS="-lm -lpthread"

build_one() { # $1=name  $2=extra flags
  name=$1; extra=$2
  printf '  %-14s %s\n' "$name" "${extra:-<default>}"
  $CC $COMMON $extra -o "$OUT/bfbench_$name" \
      "$HARNESS/bfbench.c" "$BUILD/sqlite3.c" $LIBS
}

echo "==> compiling SUTs into $OUT"
PLAIN="-DSQLITE_OMIT_CONCURRENT"
build_one stock    "$PLAIN -DSQLITE_OMIT_BF_CACHE"
build_one bf       "$PLAIN -DSQLITE_BF_INSERT_BUFFERING"
build_one bf_ro    "$PLAIN"
build_one stock_bc "-DSQLITE_OMIT_BF_CACHE"
build_one bf_bc    "-DSQLITE_BF_INSERT_BUFFERING"

if [ "$ALL" = 1 ]; then
  build_one bf_nomerge    "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_MERGE_SCAN"
  build_one bf_nowbdel    "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_WRITEBACK_DELETE"
  build_one bf_noshortcut "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_DESCENT_SHORTCUT"
  build_one bf_nocompact  "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_MINIPAGE_COMPACT"
  # Since 2026-10-06 upgrades shed cold records by default, as the reference.
  build_one bf_noshed     "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_UPGRADE_SHED"
  # D3 ablations (2026-09-30): existing-row UPDATE buffering, blind REPLACE.
  build_one bf_noupd      "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_UPDATE_BUFFER"
  build_one bf_noblind    "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_BLIND_INSERT"
  # D3c ablation (2026-12-22): UPDATE/DELETE seeks always read the leaf.
  build_one bf_nowserve   "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_WRITE_SERVE"
  # M2a ablation (2026-12-22): a merge-on-full does not cache the whole leaf.
  build_one bf_nowfull    "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_WRITE_FULL_PAGE"
  # M2 ablation (2026-10-03): leaves are never copied whole into the ring.
  build_one bf_nofull     "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_FULL_PAGE"
  # M3 ablation (2026-10-05): scan rows promote records (pre-M3), no per-leaf dice.
  build_one bf_noscan     "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_SCAN_PROMOTION"
  # Item 4 ablations (2026-10-06): dirty/write-path copy-on-access, lower-bound REF.
  build_one bf_nodirtycoa "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_DIRTY_COA"
  build_one bf_nolbref    "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_LOWER_BOUND_REF"
  # M5 ablation (2026-10-07): no 2048 B mini-page cap; growth to 4096 as before.
  build_one bf_nocap      "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_MINI_CAP"
  build_one bf_fullinval  "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_BF_NO_INCR_INVALIDATE"
  build_one bf_cap1k      "$PLAIN -DSQLITE_BF_INSERT_BUFFERING -DBF_MAX_MINI_GROW=1024"
fi

# bf_off is the same binary as bf; the runner passes --bf-cache off.
ln -sf "bfbench_bf" "$OUT/bfbench_bf_off"

# ---- 2b. bf_pre: the same driver against another revision's src/ ------------
PRE_REV=""
if [ -n "$PRE" ]; then
  PRE_REV=$(cd "$ROOT" && git rev-parse --short "$PRE")
  # OUTSIDE the repo on purpose: a nested worktree shows up as an untracked
  # directory, and full.json's "strict" gate fails on a dirty tree.
  WT="$ROOT/../.bf_pre_worktree_$(basename "$ROOT")"
  echo "==> building bf_pre from $PRE ($PRE_REV) in $WT"
  if [ -f "$WT/.bf_pre_rev" ] && [ "$(cat "$WT/.bf_pre_rev")" = "$PRE_REV" ]; then
    echo "    reusing existing worktree"
  else
    (cd "$ROOT" && git worktree remove --force "$WT" 2>/dev/null || rm -rf "$WT")
    (cd "$ROOT" && git worktree add --quiet --detach "$WT" "$PRE_REV")
    echo "$PRE_REV" > "$WT/.bf_pre_rev"
  fi
  mkdir -p "$WT/build"
  ( cd "$WT/build" || exit 1
    [ -f Makefile ] || ../configure --quiet
    make -s sqlite3.c >/dev/null 2>&1 || make sqlite3.c )
  [ -f "$WT/build/sqlite3.c" ] || { echo "no $WT/build/sqlite3.c" >&2; exit 1; }
  # Same driver, same flags, same optimisation level -- only src/ differs.
  # -I ordering mirrors COMMON: the pre tree's build/ and src/ come first.
  printf '  %-14s %s\n' bf_pre "src/ @ $PRE_REV"
  $CC -O2 $PROFILE -DSQLITE_THREADSAFE=1 -DSQLITE_DQS=0 \
      -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_DEFAULT_MEMSTATUS=1 \
      -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_DEPRECATED \
      -I"$WT/build" -I"$WT/src" -DSQLITE_BF_INSERT_BUFFERING \
      -o "$OUT/bfbench_bf_pre" "$HARNESS/bfbench.c" "$WT/build/sqlite3.c" $LIBS
  PRE_SHA=$(sha256sum "$WT/build/sqlite3.c" | cut -d' ' -f1)
fi

# ---- 3. record exactly what was built ---------------------------------------
{
  echo "{"
  echo "  \"built_at\": \"$(date -Is)\","
  echo "  \"git_rev\": \"$(cd "$ROOT" && git rev-parse HEAD 2>/dev/null)\","
  # --untracked-files=no on purpose: "dirty" has to mean "the code that built
  # this binary is not the code at git_rev", and an untracked file cannot reach
  # the amalgamation without a TRACKED build input (main.mk, mksqlite3c.tcl)
  # also changing, which shows up here anyway.  Counting untracked files made
  # every build dirty as soon as an unrelated directory existed in the tree --
  # tfg/, the thesis -- which would have failed the strict gate on every future
  # campaign for a reason that has nothing to do with reproducibility.
  echo "  \"git_dirty\": $(cd "$ROOT" && [ -n "$(git status --porcelain --untracked-files=no)" ] && echo true || echo false),"
  echo "  \"sqlite_version\": \"$(cat "$ROOT/VERSION")\","
  echo "  \"cc\": \"$($CC --version | head -1)\","
  echo "  \"common_flags\": \"$(echo $COMMON)\","
  echo "  \"amalgamation_sha256\": \"$(sha256sum "$BUILD/sqlite3.c" | cut -d' ' -f1)\","
  echo "  \"bf_pre_rev\": \"${PRE_REV}\","
  echo "  \"bf_pre_amalgamation_sha256\": \"${PRE_SHA:-}\""
  echo "}"
} > "$OUT/build_manifest.json"

echo "==> done.  manifest: $OUT/build_manifest.json"
ls -1 "$OUT" | sed 's/^/     /'
