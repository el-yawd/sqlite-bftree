# SQLite's own test suite, run against BF

This is the external correctness holdout.  Every BF oracle in `bench/` was
written by us; SQLite's Tcl suite was not, and nothing in BF was tuned
against it.

## How to run

```sh
mkdir -p build-test-noconc && cd build-test-noconc
../configure --quiet --with-tcl=/usr/lib
make -j4 testfixture OPTIONS="-DSQLITE_OMIT_CONCURRENT"
./testfixture ../test/testrunner.tcl --jobs 4 veryquick
./testfixture ../test/testrunner.tcl errors -v > errors.txt
```

- BF is on by default in every BF build: `sqlite3_initialize` installs the
  BF page cache unless the application configured its own (`main.c`).  So the
  suite runs against BF with no extra switch.  A `SQLITE_BF_DEFAULT_ON` switch
  added on 2026-10-25 was redundant and has been removed.
- `SQLITE_OMIT_CONCURRENT` matches the benchmarked build.
- The stock baseline is the same commands in `build-test-stock`, with
  `OPTIONS="-DSQLITE_OMIT_BF_CACHE"`.

## Baseline, 2026-10-25 (`veryquick`, thesis branch @ 1f4ddae45 + suite infra)

| build | result |
|---|---|
| stock (`-DSQLITE_OMIT_BF_CACHE`) | **0 errors** / 329,808 tests, 42 s |
| BF forced on, concurrency compiled in | 1,828 errors / 329,505 tests, 86 scripts; 2 hangs |
| **BF forced on, `OMIT_CONCURRENT` (the thesis build)** | **1,776 errors / 329,114 tests, 79 scripts; 2 hangs** |

The 7 scripts that fail only with concurrency compiled in are
`concurrent*.test`, which are out of thesis scope.

Getting here took three infrastructure fixes:
- `ext/session/sqlite3changebatch.{c,h}` and two tests were missing.  The
  2026-10-13 begin-concurrent merge dropped them; restored from upstream
  8a1edc2f3.
- The stock testfixture did not compile, because two BF guards lacked
  `!SQLITE_OMIT_BF_CACHE` and the make system always adds
  `-DSQLITE_BF_INSERT_BUFFERING`:
  - `bf_cache.h`'s `SQLITE_BF_CONCURRENT`;
  - `btree.c`'s `bfOnMini` reset.

## Progress

| date | change | errors | failing scripts |
|---|---|---|---|
| 2026-10-25 | baseline | 1,776 | 79 (+2 hangs) |
| 2026-10-25 | exact rowid allocation (`sqlite3BfBtreeExactLastRowid`); BfCache identified by pcache provider, not by inspecting the object | **714** | **63** (+2 hangs) |

**Exact rowid allocation.**  `OP_NewRowid` took the base B-tree's last cell
plus a per-root "largest rowid ever buffered", which was monotonic and never
cleared.  So:
- new rows did not reuse the range after DELETE or ROLLBACK, against SQLite's
  documented "one larger than the largest ROWID in the table";
- a buffered DELETE of the base's last row was ignored;
- the value outlived DROP TABLE, so a new table on the reused root page
  started at the dropped table's maximum.  A REPLACE with an explicit rowid
  then found no conflict and skipped its FOREIGN KEY action (`fkey2-13.1.2`).

It now asks a temporary read cursor for the merged last row, and positions
the write cursor on the base last cell, as stock does.
`sqlite3BtreeTransferRow` relies on that positioning: without it, `trigger2`
segfaulted.  This fixed pager2, delete, rowid, bind, trigger2,
without_rowid4, func, values, e_vacuum, auth, autoinc, fkey2, in3, vtab1,
percentile and update: every one was this root cause.  Cost: about 4% of an
insert-heavy profile (release).

**Page-cache identity.**  `sqlite3PagerOpenBfCache` decided whether the pager's
cache object was a BfCache by casting it and testing `szPage > 0`.  With an
application page cache (tkt2565) that read an arbitrary word and segfaulted.
It now checks whether the configured pcache2 `xCreate` is BF's.

**Checkpoint semantics (e_walckpt hang).**  SQLite's contract:
- a PASSIVE checkpoint never invokes the busy handler;
- a checkpoint attempted while another runs returns SQLITE_BUSY.

BF's checkpoint broke both:
- its region step opens a write transaction, whose BUSY retry loop called the
  busy handler, so a PASSIVE checkpoint against a held WRITE lock retried
  forever (the hang);
- only stock's backfill held the checkpoint lock.

Now:
- the busy handler is suspended (`nBusy=-1`, SQLite's own idiom) for PASSIVE;
- the whole BF checkpoint holds the checkpoint lock (CKPT then WRITE, stock's
  order);
- a PASSIVE checkpoint skipped for a writer reports the log's real counts, not
  -1/-1.

**Stated limits found here, not bugs:**
- **No checkpoint progress while a writer is active.**  BF's region step needs
  the WRITE lock, so with a writer active a checkpoint persists nothing:
  passive.1.4, full/restart/truncate.1.14.  Stock's checkpoints "as many
  frames as possible".  No data is lost: the records stay in the WAL.
- **File format version 3** while a region exists (bytes 18/19).  Stock
  SQLite refuses the file ("file is not a database") instead of silently
  missing BF's records.  This is deliberate: docs/design/write-path.md and
  concurrent-engine.md.

## Triage, first pass (one sample failure per script)

| category | scripts | severity |
|---|---|---|
| **Hangs** | e_walckpt (WAL checkpoint), sharedA (shared cache) | high |
| **Wrong answers / constraints not enforced** | fkey2 (FOREIGN KEY violation not raised), conflict3 (constraint not raised), in3 (IN returns no rows), triggerA, vtab1 (rows missing), incrblob2, e_blobopen (SQLITE_ABORT not raised), exclusive (rows visible that should not be), tkt2409 and tkt-313723c356 (index entry count wrong / row missing from index), percentile | **high** |
| **Rowid allocation deviates** | pager2 (972 errors alone), delete, rowid, bind, trigger2, without_rowid4, func, values, e_vacuum, auth, autoinc.  BF keeps the highest rowid it ever buffered, so after DELETE or ROLLBACK new rows do not reuse the range.  SQLite documents "one larger than the largest ROWID in the table" | medium: semantic deviation, no data loss |
| **Corruption not detected** | corruptA, corruptI, corruptK, pragma-22.2: tests corrupt the file, then expect an error, but BF answers from its cache | to analyse |
| **Locking / busy / read-only semantics** | busy2, superlock, walsetlk, walprotocol2, rdonly, walro, walro2, nockpt, e_walauto, interrupt2, exclusive2, unixexcl, io, shortread1, mmap1, walmode, walpersist, wal6 | to analyse |
| **Internal accounting differs** (WAL frame/size counts, cache stats) | wal, wal2, wal3, wal5, wal64k, walcksum, walbak, walhook, e_walhook, walvfs, walrestart, walckptnoop, sync2, zerodamage, cache, cacheflush, dbstatus, dbstatus2, memsubsys1, pcache2, stmt, mutex1, stat, update | expected?  Each needs a stated reason, not an assumption |

Failing scripts in the thesis build: `failed_noconc.txt`, next to this file.
