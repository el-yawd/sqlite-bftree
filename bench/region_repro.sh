#!/bin/sh
# C4b (2026-10-18): the mini-page region, end to end, deterministic.
#
# A checkpoint writes buffered records into the database file's region instead
# of merging them into their leaves.  Checks, against stock SQLite on the same
# statements (no region, every row in a leaf):
#   1. the rows survive a TRUNCATE checkpoint and a reopen (seeded from the
#      region), with a secondary index, a buffered DELETE and UPDATE.  The BF
#      load ends in kill -9: since 2026-10-26 the LAST clean close merges the
#      region away (sqlite3BfBtreeCloseCheckpoint), so only an unclean end (or
#      another open connection) leaves a region for a reopen to seed from;
#   2. stock SQLite refuses the file while a region exists (version 3); a
#      read-only session leaves it so, and a writing session's clean last
#      close merges it (version 2) so stock reads it;
#   3. PRAGMA integrity_check passes (it merges everything first);
#   4. DROP TABLE and VACUUM keep every row;
#   5. leaving WAL mode merges everything, empties the region, deletes the log,
#      and stock then reads the same rows.
#
# Usage: sh bench/region_repro.sh [sqlite3_buf] [sqlite3_stock]
HERE=$(cd "$(dirname "$0")" && pwd)
BIN=$(realpath "${1:-$HERE/../build/sqlite3_buf}")
STOCK=$(realpath "${2:-$HERE/../build/sqlite3_stock}")
DIR=$(mktemp -d /tmp/bf_region.XXXX)
trap 'rm -rf "$DIR"' EXIT
fail(){ echo "FAIL: $*"; exit 1; }

load() { cat <<'SQL'
PRAGMA journal_mode=wal;
PRAGMA wal_autocheckpoint=0;
CREATE TABLE a(k INTEGER PRIMARY KEY, v);
CREATE TABLE t(k INTEGER PRIMARY KEY, v, w);
CREATE INDEX tw ON t(w);
WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c WHERE x<3000)
  INSERT INTO t SELECT x*3, printf('%020d', x), x FROM c;
INSERT INTO a VALUES(1, 'drop me');
PRAGMA wal_checkpoint(TRUNCATE);
INSERT INTO t VALUES(1, 'buffered one', -1);
INSERT INTO t VALUES(2, 'buffered two', -2);
UPDATE t SET v='updated' WHERE k=9;
DELETE FROM t WHERE k=12;
WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x+1 FROM c WHERE x<300)
  INSERT OR REPLACE INTO t SELECT x*31+1, 'b'||x, x+100000 FROM c;
PRAGMA wal_checkpoint(TRUNCATE);
SQL
}
Q="SELECT count(*), total(w), total(length(v)), (SELECT v FROM t WHERE k=9), (SELECT count(*) FROM t WHERE k=12) FROM t;"

( { load; echo '.system kill -9 $PPID'; } | "$BIN" "$DIR/bf.db" ) > /dev/null 2>&1
[ -s "$DIR/bf.db" ] || fail "BF load"
load | "$STOCK" "$DIR/st.db" > /dev/null || fail "stock load"
want=$("$STOCK" "$DIR/st.db" "$Q")

"$STOCK" "$DIR/bf.db" "SELECT 1" > /dev/null 2>&1 && fail "stock opened a database with a region"

got=$("$BIN" "$DIR/bf.db" "$Q; PRAGMA bf_cache_stats" | sed -n '1p;s/^region_seeds|//p' | tr '\n' ' ')
case "$got" in
  "$want "0*|"$want ") fail "the reopen did not seed from a region: '$got'";;
  "$want "*) ;;
  *) fail "after reopen: '$got' want '$want'";;
esac

# That reopen only read, so its close left the file alone, as stock's close
# does with an empty log: still a region, still refused by stock.
"$STOCK" "$DIR/bf.db" "SELECT 1" > /dev/null 2>&1 && fail "a read-only session rewrote the file"
# A session that writes leaves frames to backfill, so its last close merges
# the region away (sqlite3BfBtreeCloseCheckpoint): an ordinary SQLite file.
"$BIN" "$DIR/bf.db" "INSERT INTO t VALUES(5,'scratch',-5); DELETE FROM t WHERE k=5;" > /dev/null || fail "write session"
got=$("$STOCK" "$DIR/bf.db" "$Q") || fail "stock cannot read the database after a clean last close"
[ "$got" = "$want" ] || fail "stock after a clean last close: '$got' want '$want'"

ic=$("$BIN" "$DIR/bf.db" "PRAGMA integrity_check")
[ "$ic" = "ok" ] || fail "integrity_check: $ic"

"$BIN" "$DIR/bf.db" "DROP TABLE a; VACUUM;" > /dev/null || fail "VACUUM"
"$STOCK" "$DIR/st.db" "DROP TABLE a; VACUUM;" > /dev/null
got=$("$BIN" "$DIR/bf.db" "$Q")
[ "$got" = "$want" ] || fail "after DROP TABLE + VACUUM: '$got' want '$want'"

# more buffered rows, a region again, then out of WAL mode
"$BIN" "$DIR/bf.db" "PRAGMA journal_mode=wal; INSERT INTO t VALUES(4,'late',-4); PRAGMA wal_checkpoint(TRUNCATE);" > /dev/null
"$STOCK" "$DIR/st.db" "INSERT INTO t VALUES(4,'late',-4);" > /dev/null
want=$("$STOCK" "$DIR/st.db" "$Q")
"$BIN" "$DIR/bf.db" "PRAGMA journal_mode=delete" > /dev/null || fail "leaving WAL mode"
[ -e "$DIR/bf.db-wal" ] && fail "the log survived leaving WAL mode"
got=$("$STOCK" "$DIR/bf.db" "$Q") || fail "stock cannot read the database after leaving WAL"
[ "$got" = "$want" ] || fail "stock after leaving WAL: '$got' want '$want'"
ic=$("$STOCK" "$DIR/bf.db" "PRAGMA integrity_check")
[ "$ic" = "ok" ] || fail "stock integrity_check: $ic"
echo "PASS: region round trip, refusal, integrity, VACUUM, leave-WAL ($got)"
