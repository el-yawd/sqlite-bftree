#!/usr/bin/env python3
"""Served write-cursor differential workload (D3c, 2026-12-22).

D3c serves a write cursor's point seek from the record cache, so an UPDATE or
DELETE of a cached row never reads its leaf and the cursor stays parked on the
leaf's PARENT page.  Every statement here first READS its rows (so they are
cached, clean, over base pages) and then writes them through every route a
write cursor has:

  * plain, repeated and self-referencing UPDATEs, sizes from empty to overflow
    (not bufferable: the leaf must be read after all), DELETE, re-INSERT,
  * REPLACE and UPSERT (ON CONFLICT DO UPDATE / DO NOTHING), rowid changes,
    UPDATE ... WHERE id IN (...), BETWEEN, UPDATE FROM, RETURNING,
  * an indexed table (index entries built from the OLD row), a UNIQUE index
    whose conflicts delete other cached rows, index-driven multi-row writes,
  * triggers that update another table, and the SAME table, mid-statement,
  * constraint failures, ROLLBACK, savepoints, mid-session checkpoints,
  * 512/1024/4096-byte pages (depth >= 3, so parents are not the root).

Usage: gen_write_serve_stress.py <seed> [n_txns] [journal]
"""
import random
import sys


def main():
    seed = int(sys.argv[1])
    n_txns = int(sys.argv[2]) if len(sys.argv) > 2 else 200
    journal = sys.argv[3] if len(sys.argv) > 3 else "wal"
    rng = random.Random(seed * 7919 + 13)
    w = print
    w("PRAGMA page_size=%d;" % rng.choice([512, 1024, 4096, 4096]))
    w("PRAGMA journal_mode=%s;" % journal)
    w("PRAGMA bf_promotion_rate=100;")
    NT = rng.choice([600, 2500])
    NU = 500

    def text():
        n = rng.choice([0, 1, 12, 12, 12, 40, 90, 200])
        return "".join(rng.choice("abcdefgh") for _ in range(n))

    def val():
        if rng.random() < 0.06:
            return "'%s'||hex(zeroblob(%d))" % (text(), rng.choice([700, 2600]))
        return "'%s'" % text()

    w("CREATE TABLE t(id INTEGER PRIMARY KEY, v TEXT CHECK(v<>'bad'));")
    w("CREATE TABLE u(id INTEGER PRIMARY KEY, a INT, k INT UNIQUE, b TEXT);")
    w("CREATE INDEX ua ON u(a);")
    w("CREATE TABLE g(id INTEGER PRIMARY KEY, n INT, v TEXT);")
    w("CREATE TABLE lg(id INTEGER PRIMARY KEY, o TEXT, n TEXT);")
    for tb, n, ex in (("t", NT, "i*2, printf('%012d',i)"),
                      ("u", NU, "i*2, i%40, i*10, printf('%012d',i)"),
                      ("g", NU, "i, 0, printf('%012d',i)")):
        w("WITH RECURSIVE c(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM c WHERE i<%d)"
          " INSERT INTO %s SELECT %s FROM c;" % (n, tb, ex))
    # t's trigger writes another table; g's writes g itself, another row and
    # the row being updated.
    w("CREATE TRIGGER t1 AFTER UPDATE ON t WHEN new.id%5=0 BEGIN"
      " INSERT INTO lg(o,n) VALUES(substr(old.v,1,20),substr(new.v,1,20)); END;")
    w("CREATE TRIGGER g1 AFTER UPDATE OF v ON g BEGIN"
      " UPDATE g SET n=n+1 WHERE id=old.id+1;"
      " UPDATE g SET n=n+length(v) WHERE id=old.id; END;")
    w("CREATE TRIGGER g2 BEFORE DELETE ON g BEGIN"
      " UPDATE g SET n=n+100 WHERE id=old.id OR id=old.id-1; END;")

    def ckpt():
        w(".output /dev/null")
        w("PRAGMA wal_checkpoint(%s);" % rng.choice(["PASSIVE", "TRUNCATE"]))
        w(".output stdout")

    ckpt()
    hot = [rng.randint(1, NT) * 2 for _ in range(12)]

    def tid():
        return rng.choice(hot) if rng.random() < 0.6 else rng.randint(1, NT * 2 + 4)

    def warm(tb, *ids):
        for i in ids:
            if rng.random() < 0.85:
                w("SELECT * FROM %s WHERE id=%d;" % (tb, i))

    def op():
        r = rng.random()
        i = tid()
        j = rng.randint(1, NU + 2)
        if r < 0.34:
            warm("t", i)
            w("UPDATE t SET v=%s WHERE id=%d%s;" % (rng.choice([val(), val(), "v||'x'", "upper(v)"]), i,
              rng.choice(["", "", " RETURNING id, v", " AND length(v)<50"])))
        elif r < 0.42:
            warm("t", i)
            w("DELETE FROM t WHERE id=%d%s;" % (i, rng.choice(["", " RETURNING v"])))
            if rng.random() < 0.7:
                w("INSERT INTO t VALUES(%d,%s);" % (i, val()))
        elif r < 0.48:
            warm("t", i)
            w("INSERT INTO t VALUES(%d,%s) ON CONFLICT(id) DO %s;" % (i, val(),
              rng.choice(["NOTHING", "UPDATE SET v=excluded.v", "UPDATE SET v=t.v||'u'"])))
        elif r < 0.52:
            warm("t", i)
            w("REPLACE INTO t VALUES(%d,%s);" % (i, val()))
        elif r < 0.57:
            k = tid()
            warm("t", i, k)
            w("UPDATE OR %s t SET id=%d WHERE id=%d;" % (rng.choice(["REPLACE", "IGNORE"]), k, i))
        elif r < 0.62:
            ids = sorted({tid() for _ in range(4)})
            warm("t", *ids)
            w("%s WHERE id IN (%s);" % (rng.choice(["UPDATE t SET v=v||'i'", "UPDATE t SET v=" + val(),
              "DELETE FROM t"]), ",".join(map(str, ids))))
        elif r < 0.65:
            warm("t", i, i + 2)
            w("UPDATE t SET v=%s WHERE id BETWEEN %d AND %d;" % (val(), i, i + 8))
        elif r < 0.68:
            warm("t", i)
            w("UPDATE t SET v=g.v||g.n FROM g WHERE t.id=g.id*2 AND g.id=%d;" % (i // 2))
        elif r < 0.70:
            warm("t", i)
            w("UPDATE OR IGNORE t SET v='bad' WHERE id=%d;" % i)   # CHECK fails
        elif r < 0.82:
            j *= 2
            warm("u", j)
            w(rng.choice([
                "UPDATE u SET a=%d, b=%s WHERE id=%d;" % (rng.randint(0, 45), val(), j),
                "UPDATE u SET b=%s WHERE id=%d;" % (val(), j),
                "UPDATE OR REPLACE u SET k=%d WHERE id=%d;" % (rng.randint(1, NU) * 10, j),
                "UPDATE u SET b=b||'q' WHERE a=%d;" % rng.randint(0, 45),
                "DELETE FROM u WHERE id=%d;" % j,
                "DELETE FROM u WHERE a=%d;" % rng.randint(0, 400),
                "REPLACE INTO u VALUES(%d,%d,%d,%s);" % (j, rng.randint(0, 45), rng.randint(1, NU) * 10, val())]))
        else:
            warm("g", j, j + 1)
            w(rng.choice([
                "UPDATE g SET v=%s WHERE id=%d;" % (val(), j),
                "UPDATE g SET v=v||'t' WHERE id IN (%d,%d,%d);" % (j, j + 1, j + 2),
                "UPDATE g SET n=n+1 WHERE id=%d;" % j,
                "DELETE FROM g WHERE id=%d;" % j,
                "INSERT OR IGNORE INTO g VALUES(%d,0,%s);" % (j, val())]))

    def reads():
        w("SELECT count(*), total(length(v)), total(id) FROM t;")
        w("SELECT count(*), total(n), total(length(v)) FROM g;")
        w("SELECT id, v FROM t WHERE id>=%d ORDER BY id LIMIT 5;" % tid())
        w("SELECT id, v FROM t WHERE id<=%d ORDER BY id DESC LIMIT 5;" % tid())
        w("SELECT id, k, b FROM u WHERE a=%d ORDER BY id;" % rng.randint(0, 45))

    for _ in range(n_txns):
        r = rng.random()
        if r < 0.35:
            op()
        else:
            w("BEGIN;")
            for _ in range(rng.randint(1, 6)):
                op()
            if rng.random() < 0.3:
                w("SAVEPOINT s;")
                for _ in range(rng.randint(1, 4)):
                    op()
                w(rng.choice(["ROLLBACK TO s;", "RELEASE s;"]))
                op()
            w("ROLLBACK;" if rng.random() < 0.25 else "COMMIT;")
        if rng.random() < 0.3:
            reads()
        if rng.random() < 0.06:
            ckpt()
    reads()
    w("SELECT count(*), total(length(o)), total(length(n)) FROM lg;")
    w("PRAGMA integrity_check;")
    return 0


if __name__ == "__main__":
    sys.exit(main())
