#!/usr/bin/env python3
"""Write-side full-page differential workload (M2a, 2026-12-22).

When a leaf's mini-page fills with buffered writes, the leaf is merged and then
copied WHOLE into the ring as its page is released; later writes are buffered
beside that copy, and a write to the base page makes the copy stale until the
next release.  What can go wrong is a copy that no longer equals its page, or a
buffered record hidden by one.  So: fill a few hot leaves with single-row
UPDATEs (each its own commit, or one transaction), then change the same leaves
by every other route -- more merges, page-sized values, splits, range deletes,
rollbacks, savepoints, checkpoints, DROP/re-CREATE, VACUUM -- reading the range
back by point lookup, forward and reverse scan and count after every step.

Usage: gen_write_full_stress.py <seed> [n_rounds] [journal]
"""
import random
import sys


def main():
    seed = int(sys.argv[1])
    n_rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 60
    journal = sys.argv[3] if len(sys.argv) > 3 else "wal"
    rng = random.Random(seed * 6007 + 5)
    w = lambda s: sys.stdout.write(s + "\n")
    psz = rng.choice([1024, 4096, 4096])
    vlen = rng.choice([20, 60, 100])
    n = rng.choice([800, 2000])
    w("PRAGMA page_size=%d;" % psz)
    w("PRAGMA journal_mode=%s;" % journal)
    w("PRAGMA cache_size=%d;" % rng.choice([10, 40]))
    fill = ("WITH RECURSIVE c(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM c WHERE i<%d) "
            "INSERT INTO %s SELECT i*2, printf('%%0%dd', i*%d) FROM c;")
    for t in "tu":
        w("CREATE TABLE %s(id INTEGER PRIMARY KEY, v TEXT);" % t)
        w(fill % (n, t, vlen, 3))

    def val(m=None):
        m = m or rng.choice([vlen, vlen, vlen, 1, vlen + 25])
        return "%s%d" % ("abcdefgh"[rng.randrange(8)] * m, rng.randrange(10**6))

    def burst(t, lo, k, txn):
        """k updates over ~one leaf of consecutive rows: fills its mini-page."""
        if txn:
            w("BEGIN;")
        for _ in range(k):
            w("UPDATE %s SET v='%s' WHERE id=%d;" % (t, val(), lo + 2 * rng.randrange(40)))
        if txn:
            w(txn + ";")

    def check(t, lo):
        hi = lo + 90
        for _ in range(6):
            w("SELECT id, v FROM %s WHERE id=%d;" % (t, rng.randint(lo, hi)))
        w("SELECT group_concat(id||v) FROM %s WHERE id BETWEEN %d AND %d;" % (t, lo, hi))
        w("SELECT id, v FROM %s WHERE id<=%d ORDER BY id DESC LIMIT 12;" % (t, hi))
        w("SELECT count(*), total(length(v)) FROM %s;" % t)

    hot = [2 * rng.randrange(1, n - 60) for _ in range(3)]
    for _ in range(n_rounds):
        t = rng.choice("ttu")
        lo = rng.choice(hot)
        burst(t, lo, rng.randint(15, 70), rng.choice(["", "", "COMMIT", "ROLLBACK"]))
        check(t, lo)
        r = rng.randrange(11)
        k = lo + 2 * rng.randrange(40)
        if r == 0:
            w("DELETE FROM %s WHERE id=%d;" % (t, k))
        elif r == 1:
            w("DELETE FROM %s WHERE id BETWEEN %d AND %d;" % (t, k, k + rng.randint(2, 90)))
        elif r == 2:
            for j in range(rng.randint(5, 60)):                     # split it
                w("INSERT OR IGNORE INTO %s VALUES(%d,'%s');" % (t, k + 2 * j + 1, val()))
        elif r == 3:
            w("UPDATE %s SET v='%s' WHERE id=%d;" % (t, val(psz * 2), k))    # overflow
        elif r == 4:
            w("UPDATE %s SET v=v||'z' WHERE id BETWEEN %d AND %d;" % (t, k, k + 40))
        elif r == 5:
            w("BEGIN;")
            burst(t, lo, 20, "")
            w("SAVEPOINT s;")
            burst(t, lo, 30, "")
            w("DELETE FROM %s WHERE id=%d;" % (t, k))
            check(t, lo)
            w("ROLLBACK TO s;")
            check(t, lo)
            w(rng.choice(["COMMIT;", "ROLLBACK;"]))
        elif r == 6 and journal == "wal":
            w(".output /dev/null")
            w("PRAGMA wal_checkpoint(%s);" % rng.choice(["PASSIVE", "TRUNCATE"]))
            w(".output stdout")
        elif r == 7 and rng.random() < 0.4:
            w("DROP TABLE u;")
            w("CREATE TABLE u(id INTEGER PRIMARY KEY, v TEXT);")
            w(fill % (n, "u", rng.choice([10, vlen]), 7))
        elif r == 8 and rng.random() < 0.3:
            w("VACUUM;")
        elif r == 9:
            w("INSERT OR REPLACE INTO %s VALUES(%d,'%s');" % (t, k | rng.randrange(2), val()))
        elif r == 10:                         # merge, then abandon the merge
            w("BEGIN;")
            burst(t, lo, 60, "")
            w("DELETE FROM %s WHERE id BETWEEN %d AND %d;" % (t, k, k + 60))
            w("ROLLBACK;")
        check(t, lo)
    for t in "tu":
        w("SELECT id, v FROM %s ORDER BY id;" % t)
    w("PRAGMA integrity_check;")


if __name__ == "__main__":
    main()
