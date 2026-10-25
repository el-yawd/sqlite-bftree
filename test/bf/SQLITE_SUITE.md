# SQLite's own test suite, run against BF

This is the external correctness holdout.  Every BF oracle in `bench/` was
written by us; SQLite's Tcl suite was not, and nothing in BF was tuned
against it.

## How to run

```sh
mkdir -p build-test-noconc && cd build-test-noconc
../configure --quiet --with-tcl=/usr/lib
make -j4 testfixture OPTIONS="-DSQLITE_BF_DEFAULT_ON -DSQLITE_OMIT_CONCURRENT"
./testfixture ../test/testrunner.tcl --jobs 4 veryquick
./testfixture ../test/testrunner.tcl errors -v > errors.txt
```

- `SQLITE_BF_DEFAULT_ON` (pcache.c / bf_config.c) installs the BF page cache
  at `sqlite3_initialize` when no application page cache is configured, as
  if every connection had run `PRAGMA bf_cache=ON` first.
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
