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

## Documented deviations (`test/bf/deviations.tcl`)

Owner, 2026-10-26: once a class of failure is reviewed and explained, the
tests should check BF's behaviour rather than keep failing.  The mechanism:
- `test/tester.tcl` loads `test/bf/deviations.tcl` in BF builds only (those
  with `PRAGMA bf_cache_stats`).  A stock build is unaffected: stock wal5
  stays 0 errors.
- Each entry holds BF's EXACT result, stock's expected result and a class.
  A listed test passes only when BF's result equals the recorded one, and is
  reported as "Ok (BF deviation, class X)".  Any other result fails, with
  "BF deviation recorded but the result changed", so a later change in BF's
  behaviour is still caught.
- Never covered: crashes, leaks and hangs.  `Error:` aborts were also excluded
  until 2026-12-15; a deterministic error can now be recorded by its exact
  message (`::bf_deviation_error`, see below).
- Generated from a recording run (`BF_DEV_RECORD=file` makes each failing
  do_test append `{name result expected}`).  Only reviewed classes are
  included: 415 entries in classes A-H plus L (stated limit) and W
  (lock-first timing), one script at a time.  Round 8 (2026-10-30) pruned
  31 that now pass natively and retired D and W: 384 entries.  superlock is
  deliberately left out: its file-swap section may hide a real bug.
- dbstatus's schema-memory figures differ between standalone and testrunner,
  so they are recorded under testrunner, the official runner.

### What still fails with the deviations in place (2026-12-15, SQLite 3.55.0)

| script | why | counted as |
|---|---|---|
| concurrent9 (1: 1.3) | **not a BF failure**: stock built with the same `-DSQLITE_OMIT_CONCURRENT` fails it too (4 errors: 1.3 SQLITE_PROTOCOL, 1.4, 2.4.2, 2.7.2).  The script, like concurrent7, has no `ifcapable concurrent` guard, and `BEGIN CONCURRENT` still parses in that build | shared baseline |

**The thesis build's true baseline is stock with the same flags**
(`build-test-stock-noconc`, `OPTIONS="-DSQLITE_OMIT_BF_CACHE -DSQLITE_OMIT_CONCURRENT"`):
4 errors / 329,411 tests, all in concurrent9.  BF: 1 error / 329,523, the
same script.  No BF failure is left outside that baseline.

**Error deviations** (owner, 2026-12-15): walcksum (16, class B) and
exclusive2 2.4/2.6/2.7 (3, class F) abort with a deterministic Tcl error, which
the result mechanism could not record.  `::bf_deviation_error(name)` holds
BF's exact error message.  Such a test passes only when its script raises
exactly that message: any other error fails ("BF error deviation recorded
but the error changed"), and so does a result matching neither.  Crashes,
leaks and hangs are still never covered.  Caveat: with these entries, 70 of
walcksum's 95 tests are deviations, so walcksum no longer checks BF's
checksums.  BF's own codec test (gate `codec`) covers the record-frame
codec.

Resolved on 2026-12-15: superlock (6.7/6.8/6.14/6.15 natively; 4.1 recorded,
class A).  Resolved on 2026-10-30 (round 8): tkt3457, pager1, io, exclusive,
sharedA (the hang) and walprotocol2 (the teardown crash).

### Round 9, 2026-12-15: superlock, a stale record cache after a file swap

superlock 6.x swaps two WAL databases under a superlock, which zeroes the
wal-index header, so the connections still open run recovery and see
"changed".  With both logs empty, BF's snapshot id (mxFrame, salts) is
(0,0,0) before and after the swap.  Recovery's `sqlite3WalBfDbChanged` would
have forced the record cache's rebuild, but it never ran in the connection
that needed it:
- the superlock's own connections close before the test reads;
- their close ran BF's PASSIVE region checkpoint
  (`sqlite3BfBtreeCloseCheckpoint`), which opens a read transaction;
- that ran recovery on the zeroed header and rewrote it, so the surviving
  connection found a valid, unchanged header.  It kept serving the old
  database's cached records, `sqlite_master` rows included (hence "no such
  table" for the swapped-in schema).

Stock's close of a connection that is not the last never touches the
wal-index.  So BF's close now skips the checkpoint entirely when its log is
empty and no deferred commit is pending.  The test is an empty log, and
deliberately not "nothing to backfill": stock's backfill counts record
frames as backfilled though no page holds them, so only the region
checkpoint covers them.  The first attempt used nLog<=nCkpt; it kept
walbak-4.x.6's log, because sqlite3WalClose saw it uncovered.

superlock-4.1 counts the frame slots of one 64-byte record frame (4) where
stock counts one 1 KiB page frame: recorded, class A.

### Round 10, 2026-12-15: ported to SQLite 3.55.0

The suite grew from 329,523 to 335,280 tests (veryquick).

| build (3.55.0, `OMIT_CONCURRENT`) | result |
|---|---|
| stock (`-DSQLITE_OMIT_BF_CACHE`), with a stock CLI | 4 errors / 335,198 tests, all concurrent9 |
| BF | **1 error / 335,280 tests: concurrent9-1.3** |

**Build the CLI with the same OPTIONS** (`make sqlite3 testfixture
OPTIONS=...`).  testrunner builds the `sqlite3` CLI that shell*.test,
misc005.sql and the other CLI-driven tests run, and it does not pass
OPTIONS.  So a "stock" directory was running BF's CLI and failed
fossildelta.clitest exactly as BF did.

What 3.55's new tests found in BF:
- **pcacheleak-2.0 (information leak, fixed).**  On a corrupt page, the
  varint parser reads past the page buffer and returns those bytes as a
  rowid.  stock pcache1 now begins PgHdr1 with high-bit-clear fields.  BF's
  pcache put pExtra, whose PgHdr begins with a pointer, right after the
  buffer, so heap addresses leaked into query results.  Now 8 zeroed bytes
  sit between the two (`BF_PAGE_OVERRUN`, bf_cache.c).
- **fossildelta.clitest and misc005.sql (2 MB `hard_heap_limit`).**  The ring
  (8 MiB) was allocated with every page cache, including `:memory:`, the
  temp database and every ephemeral table (every INSERT ... RETURNING).
  Owner: no record cache for in-memory databases.  The ring is now allocated
  only when a pager attaches the cache as its record cache, and memDb and
  tempFile pagers never do.  A `:memory:` connection now starts at 70 KB
  instead of 8.4 MB.
- That change exposed a latent double free.  `sqlite3BfCircularBufferInit`'s
  second-mutex failure path left the freed mutex and buffer pointers set.
  It is found by wal4/withM OOM injection now that a cache survives a failed
  ring allocation.
- expridx2-1.3 (new): `CACHE_WRITE` counts 3 pages where stock counts 4,
  because a single-row UPDATE is buffered and writes no table leaf.  Class A.
- memsubsys1-4.4 re-recorded (4112 -> 4104, class C); memsubsys1-2.3 was
  deleted upstream, so its entry was dropped.

## Progress

| date | change | errors | failing scripts |
|---|---|---|---|
| 2026-10-25 | baseline | 1,776 | 79 (+2 hangs) |
| 2026-10-25 | exact rowid allocation (`sqlite3BfBtreeExactLastRowid`); BfCache identified by pcache provider, not by inspecting the object | **714** | **63** (+2 hangs) |
| 2026-10-25 | rounds 2-3 (`6828826d3`, `231631f33`): checkpoint semantics, merge errors propagate, blob I/O, integrity_check, stale catch-up, cacheflush, replay error codes | **679** | **52** (sharedA still hangs; e_walckpt no longer does) |
| 2026-10-26 | round 4 (`c91f1223a`): WAL deleted at close when covered, BUSY checkpoint counts, readonly_shm reseed, backup carries every row | **590** | **49** (sharedA still hangs) |
| 2026-10-26 | round 5 (`51cb14964`): RESET_DATABASE, BUSY_RECOVERY checkpoint, empty-log reseed | **583** | **48** (sharedA still hangs) |
| 2026-10-26 | last close merges into base pages when the log has un-backfilled frames (`ffb626187`, `522ea2f84`) | **562** | **48** (sharedA still hangs; 329,520 tests, same as before) |
| 2026-10-26 | rounds 6-7 (`884688827`, `136a95804`): no empty region, recovery CKPT lock, auto-checkpoint rule | **447** | **47** (sharedA still hangs) |
| 2026-10-26 | documented deviations checked by exact value (`65dbbacb2`, 415 entries; dbstatus re-recorded under testrunner) | **36** | **10** (329,514 tests; sharedA still hangs) |
| 2026-10-30 | round 8: writes buffer only in WAL mode; BF hint allocations benign; stock WRITE-lock order and wait without BEGIN CONCURRENT; 31 stale deviations pruned (384 left) | **25** | **4** (329,523 tests, 39 s; no hang) |
| 2026-12-15 | round 9: close skips the region checkpoint on an empty log (superlock 6.x); superlock-4.1 recorded (385 entries).  Stock with the same OMIT_CONCURRENT flag: 4 errors, all concurrent9 | **20** | **3** (329,523 tests; concurrent9 fails on stock too) |
| 2026-12-15 | error deviations (owner): walcksum 16 (B) + exclusive2 3 (F) recorded by exact message, 19 entries | **1** | **1** (concurrent9, shared with stock built with the same flags: 4 errors) |
| 2026-12-15 | **ported to SQLite 3.55.0**; pcache overrun guard; no ring for memDb/temp/ephemeral pagers; ring-init double free | **1** | **1** (335,280 tests; stock 3.55 with the same flags: 4, concurrent9) |

### Round 8, 2026-10-30: rollback-journal writes and BEGIN CONCURRENT leftovers

**Write buffering only in WAL mode** (`bfWriteBufferOk`, bf_btree.c).  In
rollback-journal mode, COMMIT flushed every buffered record into its base page
(`sqlite3BtreeCommitPhaseOne`), so buffering bought nothing.  It only moved
the page writes, and the journal they create, to COMMIT.  That broke what the
mode promises about the journal mid-transaction:
- tkt3457, pager1-33, io-4.2.2 and exclusive-6.2 copy or rename the journal
  mid-transaction;
- sharedA hung waiting on one.

Now insert, blind insert, update and write-back delete all write through
unless the pager is in WAL mode.  The record cache still serves reads in
every mode.  The same change fixed what had been recorded as deviations:
- the lock level (cache-2.3.3, 2.4.3);
- deferred freeing (shortread1-1.2);
- page layout (pragma-22);
- cacheflush-1.3.2, stmt-1.6/2.x, stat-2.1, io-4.2.1 and exclusive-6.3.

Every benchmark configuration runs in WAL mode.  The harness loader
(`journal_mode=off`) now writes through.

**Benign hint allocations.**  Rollback-mode writes now take the write-through
path, which exposed two BF allocations that swallow SQLITE_NOMEM by design:
- the known-leaf bitmap (`sqlite3BfLeafBitSet`): a missing bit costs a leaf
  read;
- the descent shortcut's scratch buffer (`btreeBfServeFromCache`): a failure
  falls back to an ordinary descent.

malloc.test's fault injection counted both as unreported failures (malloc-6,
malloc-26).  They are now bracketed with `sqlite3BeginBenignMalloc`, as SQLite
does for its own hints.  Both were found with a gdb breakpoint on
`sqlite3Fault`.

**Stock WRITE-lock behaviour without BEGIN CONCURRENT.**  Two C4c mechanisms
exist for group commit, and a build with `SQLITE_OMIT_CONCURRENT` never defers
a commit (`pager.c` arms the group sync off):
- *Lock-first* (btree.c): the WRITE lock was taken before the snapshot, so
  BEGIN EXCLUSIVE racing a commit got the new snapshot instead of
  BUSY_SNAPSHOT.  This produced the walprotocol2 teardown crash (round 7, via
  the still-armed callback) and the class D/W deviations.
- *In-process wait* (`walWriteLock`): every WRITE attempt waited up to
  100 ms, on top of the busy handler.  busy2 1.x.3 waited 3.0 s on a 1 s
  timeout, about 100 ms per retry (19 busy-handler sleeps summing to exactly
  1,000 ms; measured with gdb).

Both are now compiled only with BEGIN CONCURRENT.  The thesis build takes
stock's order, and only the busy handler waits (1.005 s).
- walprotocol2, busy2 and walsetlk pass natively.
- wal2-5.1 was re-recorded: its lock sequence still contains the region
  step's CKPT-then-WRITE (class A).
- Classes D and W are retired.  cache-1.2 and 2.3.6/2.3.8 count resident
  pcache pages, so they were reclassified to F, now "page-cache residency".

Gate `--full` 60/60 after each change.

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

### Round 3, 2026-10-25

**Failed merges were swallowed (triggerA, malloc).**  A merge of buffered
records into base pages (`bfFlushOneMiniPage`) whose `sqlite3BtreeInsert`
failed (NOMEM in a balance, IOERR journalling a page) counted the failure and
went on.  Every caller up to COMMIT ignored it.  So in journal mode the
transaction committed without the rows that failed to merge: they survived
only in the cache, and were gone after the process exited.  It also kept
writing to a tree that SQLite considers possibly inconsistent after a failed
write.

Now the first failure stops the merge and becomes sticky, like the pager's
`errCode` (`bfFlushFail`):
- no further merge runs;
- `sqlite3BtreeInsert` and `sqlite3BtreeDelete` (via wrappers), the read
  paths that merge (`BF_FLUSH_CHECK`), savepoint open, VACUUM, DROP and COMMIT
  all return it, so the statement fails and the VDBE rolls back.

The error clears only when a rollback undoes the half-written pages:
- a full rollback;
- a savepoint rollback to a level opened before the failure (`iFlushSp`).

Incremental rollback is refused while the error is set.

**Benign allocations.**  Allocations whose failure has a correct fallback are
now bracketed with `sqlite3BeginBenignMalloc`, SQLite's own convention (cf.
pcache1):
- clean record caching (`BFOP_CACHE` / `BFOP_PHANTOM`) and full-page copies;
- the incremental-rollback touch list (falls back to the full rebuild);
- the dirty and unlogged page lists (fall back to a full map walk).

**Blob I/O on buffered rows (incrblob2-5.6).**  `sqlite3BtreePayloadChecked`,
the `sqlite3_blob_read` path, read the physical cell even when the row existed
only as a buffered record.  So in WAL mode, a blob read of any committed but
unmerged row returned **empty data with no error**.  Now:
- blob reads are served from the record cache, as `sqlite3BtreePayload`
  already was;
- blob writes merge the table, re-seek onto the base cell, and drop the
  cache's now-stale copy;
- a merge no longer invalidates open blob handles on the rows it
  re-inserts: their content is unchanged, and stock would not invalidate them.

**integrity_check under buffering (tkt2409).**  The page walk counted a rowid
table's base cells only, while indexes are written through.  So any
`PRAGMA integrity_check` taken while rows were buffered reported "wrong # of
entries in index", although the data was right.  Rowid tables with buffered
rows are now counted through the merged scan, the `count(*)` path, which
reads only.

**Record index left behind by a failed read begin (tkt-313723c356).**  A
`BeginRead` that fails after loading the new WAL header (a failed xShmLock)
consumes the "changed" signal.  The record-index catch-up ran only on that
signal.  So the next begin saw "no change", the cache was rebuilt from an
index describing the older log, and it replayed old row versions: a stale
read.  The catch-up now runs whenever the index is behind the snapshot
(`sqlite3WalBfBehind`).

**sqlite3_db_cacheflush (cacheflush).**  It wrote dirty pages but not the
transaction's buffered records, so nothing an INSERT had buffered reached the
file.  It now merges them first.  Remaining difference, cacheflush-1.3.2:
- stock does not write a page an open SELECT has pinned;
- BF's merge saves and re-seeks open cursors, as every BF merge does, which
  releases the pin, so that page is written too.

**Replay errors reported as SQLITE_FULL (corruptL-17.2, a regression this
round exposed).**  The replay's leaf lookup (`bfLeafForKey`) returned 0 both
for "no leaf" and for a failed descent.  So a corrupt or unreadable page
counted as a dropped record, which the rebuild reports as "database or disk is
full".  The lookup now returns the descent's error (`BfLeafFn` takes `pRc`),
and the replay stops with it.  The case was hidden before round 3, because the
checkpoint swallowed the merge error and stock's backfill reported the
corruption instead.

**Leak: `bfCacheCreate`'s mutex** was not freed when the hash-table
allocation failed (triggerA-3: 6 x 40 bytes).  Found with an
`SQLITE_MEMDEBUG` testfixture (`build-test-memdbg`).

### Round 4, 2026-10-26: the WAL group

**The WAL outlived every close (wal5-1.x.7, walpersist, walmode).**  BF
forced `SQLITE_FCNTL_PERSIST_WAL` on every connection.  Two consequences:
- the last close never deleted the log;
- the application's own setting was overridden.

The reason had been that stock's close-time checkpoint skips record frames.
Now `sqlite3WalClose` decides per close: it keeps the log only when it may
hold records that no page or region has.  Concretely, it deletes the log iff
this connection's last materialise covered it to its end (`iBfCovered`, same
salts).  Checked: a writer closing last, a reader closing last, and a stale
reader closing last all reopen with every row.

**BUSY checkpoints reported -1/-1 (wal5 2.4.x, 5.x.6).**  FULL, RESTART and
TRUNCATE checkpoints that cannot run the region step under a writer return
SQLITE_BUSY, as stock's do.  They now report the log's real frame and
backfill counts; -1 is for errors and non-WAL databases.

**readonly_shm readers missed changes (walro2 3.2.1, 4.1.3).**  With an
unreliable -shm and an empty log, a log truncated back to 0 bytes looks the
same before and after, while the region in the database file has moved on.
Stock resets its page cache on every such read transaction.  BF now reseeds
the record index from the region in exactly that case.  A first version
also reseeded with a non-empty log; that was wrong (walro2 got worse), and it
was narrowed to stock's condition.

**Backup lost rows (walbak-3.1.2, 4.x).**
- *Destination:* its old buffered records replayed over the copied pages.  It
  now gets VACUUM's treatment: merge and stage the markers when the backup
  locks it, and drop the cache after the copy commits.
- *Source:* committed records in the log or the region are in no b-tree page.
  Each step now merges every record into the base b-trees first (as leaving
  WAL mode does), so the copy is an ordinary database, readable in rollback
  mode, in `:memory:` and by stock SQLite.
- *Record-only commits* write no page, so stock's per-page backup update
  never saw them.  Staging a record payload now restarts any backup of that
  pager.

**Benign soft-create page allocation (backup_malloc).**  `bfCacheFetch` with
createFlag==1 may fail; the pager spills and retries with createFlag==2.
pcache1 marks that allocation benign, and BF now does too.

### Round 7, 2026-10-26: class U (the unexplained 3%)

**Auto-checkpoint deviated from SQLite's documented rule (e_walauto 12.5).**
SQLite: "a checkpoint is run after a commit if the WAL has N or more
frames".  BF throttled it to once per N *new* frames, for BEGIN CONCURRENT
throughput (2026-10-18), so a checkpoint a reader blocked was not retried
when the reader left until N more frames arrived.  Now:
- the throttle applies only with BEGIN CONCURRENT compiled in;
- the thesis build (`OMIT_CONCURRENT`) checkpoints after every commit past
  the threshold, as stock does;
- the per-commit cost is avoided where it was waste: while the backfill is
  still behind this connection's last region step (a reader blocks it), a
  PASSIVE checkpoint skips the region step and backfills up to that existing
  coverage (`sqlite3WalBfReuseCover`).

Measured on the e_walauto scenario (1,000 commits under a long reader):

| | WAL size | backfill progress after the reader leaves |
|---|---|---|
| stock | 1.58 MB | next commit |
| BF, throttled | 0.89 MB | stalled |
| BF, now | 0.86 MB | next commit (up to coverage), then restarts |

What remains in e_walauto is exact frame counts (class A).

**busy2:** 1.x.3 is lock-first timing (class D); 2.x is frame counts (class A).

### Round 6, 2026-10-26: class A, the WAL footprint (72% of what remained)

**An empty region was written on every first checkpoint.**  A checkpoint
whose log held no record states or KILLs still appended a pages-only region
segment, i.e. a region commit: extra frames, an extra page, and format 3, for
a database that never buffered a row.  Pages-only segments serve a reader
crossing a later log restart, and only along an existing segment chain.  So
they are now written only when a region already exists; without one, a
crossing reader rebuilds in full anyway.  A checkpoint of unbuffered rows now
matches stock frame for frame.
- wal5: 188 -> 136
- wal: 93 -> 41
- walbak: 11 -> 6
- unixexcl: 2 -> 1
- walckptnoop: passes

**SQLITE_PROTOCOL after a damaged -shm header (walsetlk 1.7).**  BF's
checkpoint holds the CKPT lock across its region step.  If that step had to
recover the wal-index header, recovery asked for every lock this connection
"did not hold", the CKPT lock included.  It got SQLITE_BUSY from its own lock
every time and gave up with SQLITE_PROTOCOL.  Stock's checkpoint survives the
same damage.  Recovery now skips the lock BF holds.  The first attempt set
`ckptLock` instead, which the read path also interprets: the gate caught it
losing committed rows in the crash oracles, and it was reverted before
commit.

**What is left in class A is BF's real footprint:**
- region pages and the region commit's frames when rows ARE buffered;
- variable record frames.

One mismatch in it is behavioural and is a stated limit: with a reader on an
older snapshot, a FULL/RESTART/TRUNCATE checkpoint first appends its region
commit, which that reader cannot see, and so returns SQLITE_BUSY where
stock's succeeds (wal5 5.x.8).

**superlock 6.x moved from 1 to 4 errors** with the recovery fix.  This is the
swap-files-under-a-stale-shm section (see round 5); checkpoints that used to
stop at SQLITE_BUSY now proceed.  An ordinary cross-connection schema change
was checked separately and is seen correctly.

### Round 5, 2026-10-26: locking and file-level scripts

**RESET_DATABASE corrupted (resetdb-620/630).**  VACUUM in reset mode merged
the buffered records into a database being treated as empty, and ran off
the end: SQLITE_CORRUPT.  A reset discards all content, so it now discards
the buffered records (`sqlite3BfBtreeDiscardAllDirty`).  It also notes each
discarded leaf as flushed, so the reset's commit logs markers that stop
replay from bringing the records back.

**Checkpoint under a superlock raised an error (superlock 2.5-5.x).**  When
the region step cannot even read the log (SQLITE_BUSY_RECOVERY), the
checkpoint now returns SQLITE_BUSY with -1/-1, as stock does.  The extended
code had escaped as a "database is locked" error.

**Empty log, changed database (generalises round 4's readonly_shm fix).**
When BeginRead reports "changed" and the log is empty, the database file is
the whole state and its region may have moved on: another connection
checkpointed and deleted the log, or the file was replaced.  BF now reseeds
the record index from the region (`sqlite3WalBfDbChanged`), the analogue of
stock's pager_reset on "changed".

**Investigated, not fixed: superlock 6.x.**  The test swaps database and WAL
files behind SQLite's back, leaving the `-shm` unswapped, so connections
closing during the swap see a stale log index.  With the stale index
reporting an empty log, a BF connection deleted a WAL whose record frames
nothing else held.  Stock survives because its backfill copies pages.  This
is a pathological external-overwrite scenario, and it already failed at
baseline.

**Not bugs, round 5:**
- **Format version 3** (as corruptA):
  - rdonly-1.4/1.5: write-version 3 means "read-only, from a newer SQLite" to
    stock, and is BF's writable region format.  Consequence: BF would open as
    writable a file a future SQLite marked version 3.
  - memdb1-810/820: a closed BF database left its rows in the region (format
    3), which an in-memory database does not read.  **Changed 2026-10-26 (owner
    decision):** the last connection to close merges every record into base
    pages and frees the region (`sqlite3BfBtreeCloseCheckpoint`).  A cleanly
    closed BF database is now an ordinary format-2 SQLite file that stock
    SQLite reads.  "Last" is detected by the test sqlite3WalClose uses: an
    EXCLUSIVE file lock, held to the close.  memdb1-810/820 pass.  830
    expects a checkpoint of a WAL-less copy to report "malformed", which
    stock's backfill detects and BF's merge does not reach.
- **Hot-journal / I/O pattern:** tkt3457 (copies a journal a buffered
  transaction never created) and io-4.2.1 (expects a journal right after a
  buffered INSERT).
- **Deferred freeing:** shortread1-1.2.  A buffered DELETE of a row with
  overflow pages frees them at merge, so `freelist_count` lags.
- **Page-cache residency:** exclusive2-1.9.  The test edits the change counter
  so an exclusive-mode connection keeps serving stale cached pages, and
  expects the stale answer.  BF keeps no leaf pages resident (one pool), so
  it re-reads and returns the current data.
- **Frame counts:** interrupt2-4.2, e_walhook-3.1.2, walrestart, walvfs.  BF's
  checkpoint adds frames.
- **Lock order:** walprotocol2-2.3/2.4.  BF write transactions take the WRITE
  lock before the snapshot (C4c, `sqlite3WalBfWriteLockFirst`), as stock's
  `SQLITE_ENABLE_SETLK_TIMEOUT` builds do.  So a BEGIN EXCLUSIVE racing
  another commit gets the newest snapshot instead of SQLITE_BUSY, and waits
  up to 100 ms for the lock even without a busy handler.  No stale write is
  possible; the timing is observably different.
- **Lock level:** cache-2.3.3/2.4.3.  Buffered writes spill no page, so the
  connection holds RESERVED, not EXCLUSIVE.
- **Layout and bookkeeping:** stat-2.1 (dbstat page layout) and mutex1
  (BF allocates its own mutexes).
- **Out of scope:** concurrent9 uses BEGIN CONCURRENT.

**Refined the same day: merge only when stock's close would write.**  The
first version merged at every last close where a region existed, and was
wrong twice:
- waloverwrite-1.x.9 (a new failure): a session that only READ a database
  holding a region rewrote the file at close.  The test then paired that
  file with another log, and the result read as corrupt.
- e_walckpt 3.2.x: its xWrite callback fired during the close and segfaulted
  the harness, so the script stopped early.

The merge now runs only when the log has frames not yet backfilled, which is
exactly when stock's close writes the database file.  A read-only session,
or a close right after a full checkpoint, leaves the file as it found it.
waloverwrite passes again, and e_walckpt runs to completion with its earlier
20 classified errors.

**Not bugs, round 4:**
- **Frame format:** walcksum and wal-18.  Their Tcl helpers address frames
  at `32 + n*(24+pgsz)`.  BF's record frames are variable-length (C4a), so
  the offsets they rewrite are not frame boundaries.
- **Counts:** wal5, wal, wal2, walro, walro2, walbak.  The region adds 3-4
  database pages and about 3 frames per checkpoint, which changes page,
  frame and file-size counts.
- **Lock sequences:** wal2-5.1 and 6.4.10.2 assert the exact xShmLock call
  sequence.  BF's checkpoint takes CKPT then WRITE for its region step.

**Not bugs: tests that assume the I/O pattern of an unbuffered write.**
- **Hot-journal copies:** sharedA (hang), malloc-14, exclusive-6.2/6.3.  They
  copy `*-journal` in the middle of a transaction whose INSERT BF buffered.
  No page was written, so no journal exists.  6.3's "extra rows" are the
  original connection's own uncommitted rows: 6.2 failed before reopening.
- **Ring pre-allocation:** incrblob2-7.x (`memory_highwater < 5 MB`).  The
  8 MiB ring is allocated at open.  The zeroblob insert itself costs the same
  as stock (+2.28 MB in both builds).
- **Page layout:** pragma-22.  The test overwrites byte 15000.  BF's file has
  the same rows and passes integrity_check, but its cells sit on different
  pages, so the same byte corrupts different content.  The corruption is
  still detected, with a different first message.
- **Sync count:** walcrash-5/6 (not in veryquick).  They crash at the 13th
  WAL sync and expect 33 or 34 rows.  BF's checkpoint syncs the WAL twice (the
  region commit, then stock's backfill), where stock syncs it once.  So sync
  13 falls inside the first post-checkpoint INSERT's commit, and 32 rows (that
  INSERT lost in the crash) is a legal outcome.  Counted per statement with a
  testvfs xSync filter.  Stock passes, 0 errors.
- **Format version:** corruptA-2.1.  It sets the read version to 3 to make the
  file unreadable; 3 is BF's region format, so BF opens it.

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
