#!/bin/sh
# Deferred commit + ROLLBACK TO that discards spilled frames, then ROLLBACK
# (2026-12-22).
#
# As discard_carry_repro.sh, but the spilled frames that carried an earlier
# transaction's deferred commit are discarded by a ROLLBACK TO.  The savepoint
# undo dropped their ops at once ("already in base pages the savepoint does not
# undo"); the ROLLBACK of the whole transaction then undid those pages too, and
# row 608 lost its acknowledged update.  Found by difftest group8
# gen_write_full_stress seeds 13 and 17, delta-reduced from 4,241 lines.
#
# Usage: sh bench/savepoint_carry_repro.sh [sqlite3_buf] [sqlite3_stock]
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=$(realpath "${1:-$HERE/../build/sqlite3_buf}")
STOCK=$(realpath "${2:-$HERE/../build/sqlite3_stock}")
DIR=$(mktemp -d /tmp/bf_scarry.XXXX)
trap 'rm -rf "$DIR"' EXIT

script() {
  cat <<'EOF'
PRAGMA page_size=1024;
PRAGMA journal_mode=wal;
PRAGMA cache_size=10; PRAGMA bf_group_commit=8;
CREATE TABLE t(id INTEGER PRIMARY KEY, v TEXT);
WITH RECURSIVE c(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM c WHERE i<2000) INSERT INTO t SELECT i*2, printf('%0100d', i*3) FROM c;
CREATE TABLE u(id INTEGER PRIMARY KEY, v TEXT);
WITH RECURSIVE c(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM c WHERE i<2000) INSERT INTO u SELECT i*2, printf('%0100d', i*3) FROM c;
UPDATE u SET v=v||'z' WHERE id BETWEEN 576 AND 616;
DELETE FROM t WHERE id BETWEEN 600 AND 662;
UPDATE u SET v='aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa422765' WHERE id=608;
BEGIN;
UPDATE u SET v='hhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhhh964582' WHERE id=600;
UPDATE u SET v='cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc472630' WHERE id=634;
SAVEPOINT s;
UPDATE u SET v='gggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggggg862650' WHERE id=596;
SELECT count(*), total(length(v)) FROM u;
ROLLBACK TO s;
ROLLBACK;
SELECT id, v FROM u WHERE id=608;
EOF
}

{ script; printf 'PRAGMA bf_cache_stats;\n'; } | "$BIN" "$DIR/bf.db" > "$DIR/bf.all" 2>&1
script | "$STOCK" "$DIR/st.db" > "$DIR/st.out" 2>&1
grep -vE '^[a-z_]+\|' "$DIR/bf.all" > "$DIR/bf.out"
n=$(grep '^rollback_discard_carried|' "$DIR/bf.all" | cut -d'|' -f2)
if ! cmp -s "$DIR/bf.out" "$DIR/st.out"; then
  echo "savepoint_carry: BUG -- acknowledged deferred commits lost by ROLLBACK TO + ROLLBACK (carried=${n:-?})"
  diff "$DIR/bf.out" "$DIR/st.out" | head -10
  exit 1
fi
# Vacuity guard: the script must still reach the discarded-frames path.
if [ "${n:-0}" -eq 0 ]; then
  echo "savepoint_carry: VACUOUS -- rollback_discard_carried=${n:-?}; retune the script"
  exit 1
fi
echo "savepoint_carry: OK (rollback_discard_carried=$n)"
