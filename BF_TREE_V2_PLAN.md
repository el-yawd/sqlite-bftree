# BF-Tree v2 — the plan

**The single planning document for this fork.**  It merges what used to be four
overlapping files: `BF_TREE_V2_PLAN.md` (the staged route), `BF_TREE_V2_PARITY_PLAN.md`
(reference gaps, Stages A–D), `BF_TREE_V2_PERF_PLAN.md` (the write-path profile work) and
`BF_TREE_V2_AGENT_HANDOFF.md` (live state, ordered backlog, progress log).  Those four
disagreed with each other about what was done; one file cannot.

`BF_TREE_V2_KNOWLEDGE.md` stays separate on purpose — it is the *map* (paper model, field
tables, bugs to avoid by construction), not a plan, and it is read first.

---

## 1. How to work in this repo

1. Read, in order: `BF_TREE_V2_KNOWLEDGE.md`, then this file, then the source and benchmark
   files for the task.
2. **Source and measured artifacts are truth.  Prose here is a claim to verify.**  Every
   status line in §3 carries the `file:line` or commit that backs it; if you find it wrong,
   fix the line and log the correction — do not work around it.
3. Before editing, read `git status` and the relevant diff.  Preserve uncommitted work; do
   not revert it merely because it is uncommitted.
4. One bounded item at a time.  Profile or reproduce before changing performance-sensitive
   code (§6 is the method).
5. **A mechanism that cannot be switched off does not land.**  Every mechanism ships with a
   `SQLITE_BF_NO_*` switch or a PRAGMA *and* a counter, or it is unattributable at the
   **H3 ablation campaign** and invisible to the oracles when it silently does nothing.
6. Validation per change is **correctness only** (§6.1).  Full campaigns run at the named
   H3/H4/H5/H6 campaign gates, not per change.
7. **Before ending any turn that changed code, tests, benchmark config, docs, or a design
   decision, update this file:** §2 current state, the relevant backlog item, and a dated
   entry appended to §9.  Record commands actually run and their exact outcomes.
8. Never quote smoke/tripwire throughput as a result.  Mark it `NOT QUOTABLE`.
9. Never report a hit rate without `cached_records` and `evictions`; add bytes/record and
   records/mini-page where available.
10. If stuck, log the blocker in §9 with the smallest reproducer, the diagnostics, the
    hypotheses already ruled out, and the next thing to try.  Do not hide it.
11. Do not rewrite old progress-log entries.  Append corrections; mark superseded
    conclusions explicitly.
12. Edit `src/`.  Never edit `build/`, `tsrc/`, or the amalgamation.

## 2. Current state — verified 2026-09-21

> **2026-09-24 — read this box first; it supersedes the D1 state below it.**  A new
> crash-differential oracle (`bench/crash_oracle.py`) and a full-ROLLBACK generator
> (`bench/gen_rollback_stress.py`) found **eight correctness bugs, five of them committed-data
> loss or torn transactions**, all in code committed before today and all invisible to every
> existing oracle.  All eight are fixed in the **uncommitted** working tree (WAL payload **v3**,
> `BFWAL_OP_CLEAR`).
> See the 2026-09-24 entry in §9 for evidence, the D1 item for the per-bug list, and §3.2 for
> what the write path now does.  **Every throughput and WAL-volume number in this file predates
> these fixes and is unverified against them** — rollbacks now replay the log, flushes log a
> CLEAR per leaf, and group commit no longer defers a commit that writes pages.  Nothing has
> been re-measured (correctness-only gate, §6.1).

### 2.1 Repository

* Branch `main` at **`b0026ba`** *"ring: file a freed block under a class it actually fits,
  and audit the rest"*.

The working tree holds three unrelated categories of change.  Read them separately — only the
first is what V0 gates.

**1. Source changes, under V0.**  `src/bf_btree.c`, `bf_cache.{c,h}`, `bf_circular_buffer.c`,
`bf_config.c`, `bf_mapping.c`, `bf_mini_page.c`, `bf_wal.{c,h}`, `pager.{c,h}`.  This is the
**dead-code sweep**: 37 unreachable symbols removed, including the `bfGlobalCache` singleton and
the `SQLITE_CONFIG_BFCACHE`/`_SIZE` opcodes — which were not merely dead but a latent collision,
30 being SQLite's own `SQLITE_CONFIG_ROWID_IN_VIEW`.  The diff was **+22 / −653 at 2026-09-21**,
and that ratio is the point: it is a deletion sweep, and **no behavioural change is intended**.
**It has not been built or gated.  That is V0.**

**2. Plan consolidation.**  This file rewritten in place; `BF_TREE_V2_PARITY_PLAN.md` and
`BF_TREE_V2_PERF_PLAN.md` removed; the untracked `BF_TREE_V2_AGENT_HANDOFF.md` removed after its
content was absorbed; `CLAUDE.md` repointed.

**3. Untracked `tfg/`** — the thesis write-up (`tfg/paper.typ`).

`bench/harness/configs/steady.json` shows as modified, but only a stale document reference inside
a comment array was repointed.  **No benchmark configuration changed** — in particular its
`warmup_seconds` was already 900 and was not touched.

> Correction, 2026-09-21: the previous handoff recorded HEAD as `54f4ae6` and described the
> free-list class-selection fix as the pending behavioural change in the working tree.  That
> fix is **committed** (`b0026ba`), and `BF_TREE_V2_PARITY_PLAN.md` was committed with it.

### 2.2 Phase status

| phase | state |
|---|---|
| **0** — port the 3 durability-agnostic leaf modules | **DONE** — `bf_mini_page.c`, `bf_circular_buffer.c`, `bf_mapping.c`, `bf_cache.h`, whole-file guarded by `SQLITE_OMIT_BF_CACHE`, inlined into the amalgamation |
| **1** — read cache + write-through | **DONE** (`8dba75c`) — lifecycle, config/pragmas, `pcache2` activation, btree read hooks, descent shortcut |
| **2** — record-granular physiological WAL | **DONE** (`3bf3fb2`), **ON by default** (`main.mk` adds `-DSQLITE_BF_INSERT_BUFFERING`) — write-back insert and **delete**, commit-time record logging, recovery replay, checkpoint materialisation, forward and reverse merge scans, merged `Count`, transaction grouping, mini-page compaction. WAL payload v2 persists both leaf and table-root pgno, fixing the 2026-09-22 recovery corruption; **v3 (2026-09-24, uncommitted)** adds `BFWAL_OP_CLEAR` so replay never re-applies a flushed op, and ROLLBACK rebuilds the cache from the log instead of emptying it. **Existing-row UPDATE is buffered since 2026-09-29** (D3-core + D3a, `SQLITE_BF_NO_UPDATE_BUFFER` to ablate; §3.2). Two contracts remain open: **D1** (remaining recovery/checkpoint edge cases) and **D2** (what an acknowledged commit guarantees) |
| **3** — measurement campaign + reference parity | **IN PROGRESS** — this is where all remaining work in §5 lives |
| **4** — the faithful file-incompatible branch | not started; §7.3 |

### 2.3 The numbers that are currently defensible

Steady state, **within campaign**, single-threaded, buffered I/O, 100 B values, scrambled
Zipf, cgroup-constrained.  Cross-campaign numbers are not comparable — stock alone has spanned
3.2x.

| workload | vs stock | accompanying evidence |
|---|---|---|
| inserts | **3.96x** (was 0.22x before the 2026-09-15 fixes) | |
| point reads, larger-than-memory, zipf 0.9 | 1.06x | 1.20x fewer read bytes; 33.9% record hit |
| point reads, larger-than-memory, zipf 0.99 | 1.02x | 1.29x fewer read bytes; 53.7% record hit |
| point reads, saturated ring (16 MiB / 4M rows), zipf 0.9 / 0.99 | 0.95x / 0.97x | 31.9% / 49.2% record hit |
| update, mixed read/write | parity | |
| WAL volume, `bf_group_commit=32`, inserts | ~**30x less** than stock — 264 vs 8,636 B/op | 1.00 record frame per **WAL commit**, where **983 WAL commits absorbed 30,720 SQL transactions** (`group_deferred = 30048`) |

Provenance for that last row: `bench/harness/results/sweeps/results.jsonl`, experiment
`group_commit`, dataset v64, `insert=100`.  **Read its denominator carefully.**  `wal_commits`
counts WAL commit *events*, not SQL transactions: a deferred transaction stages nothing
(`bf_btree.c:583-590`), dirties no page, and `sqlite3PagerCommitPhaseOne` returns early
(`pager.c:6684-6688`) without calling `sqlite3WalFrames` at all.  So "1.00 record frame per
commit" at group 32 means roughly **one frame per 31 committed transactions**, not one frame per
transaction — and the metric silently embeds the deferral window that D2 is about.  The same
number at `group_commit=1` would mean something entirely different, and **we do not currently
quote it** (H6).  `report.py`'s column is labelled `rec frames/commit`, which is where the
ambiguity comes from.

Write-path caveat: with auto-checkpoint on, inserts reach **2.58 page frames/commit** once
checkpoints materialise the records.  "One frame per commit" is a claim about what a *commit
emits*, not about total bytes on disk.  `write_amp` measures both.

**Read these as steady state, and distrust any read number that is not.**  The record cache
keeps filling for minutes: the same workload and build measured 53.8% / 60.5% / 69.6% hit rate
at 5 / 20 / 60 s of warmup with `evictions=0` throughout.  900 s is the larger-than-memory warmup floor **for `steady`'s shape, and only for it**
— 420 s never evicted there, so every number taken at 420 s was mid-fill.  The floor does not
transfer to another shape: `steady.json` records that the fill is driven by **operations, not
wall clock** (a build 16% faster cached 17% more records in the same 420 s).  See H2.  Two earlier
claims (1.15x reads, and the "corrected-budget" 1.077x/1.229x) were that transient.

The historical steady-state cells above predate the derived size classes and copy-on-access, and predate the current cache split.  **They
are not measurements of the current tree.**

### 2.4 Two measured constraints currently dominate the evidence

1. **FIFO retention — CORRECTED 2026-09-24 (H1b): mostly a metric artifact.**  The figures
   below are lookup ratios that read 10–15 points low; per read, the engine matches a model of
   its own policy and copy-on-access recovers ~2 points and no throughput.  Kept for the record:
   Every steady-state cell sits **18–25 points below the Zipf ideal** for
   the number of records it actually caches (33.9 vs 54.7; 53.7 vs 71.7; 31.9 vs 57.2; 49.2 vs
   71.7).  The ring evicts the oldest record, not the coldest.  Addressed by the
   copy-on-access second-chance region (landed `c99c040`).  The mechanism is not in doubt — the
   comparison is against the Zipf ideal **at the occupancy each cell actually reached**, so it
   already controls for how much is cached, and the ring's order is FIFO by construction.  What
   is unmeasured is **how much of the gap the remedy recovers**: the region *without* the REF
   discard returned +1.2 points of hit rate for −3.6% ops, and the landed pairing has no
   steady-state number at all (H1b).  The fix is not a CLOCK policy — CLOCK is in neither the
   paper nor `../bf-tree`.
2. **Buffered I/O masks the value of avoided reads, while code-parity gaps remain under
   investigation.**  BF reads 20–29% fewer bytes and converts almost none of it into throughput,
   because under buffered I/O an avoided miss is usually an OS page-cache hit.  This is not yet
   grounds for saying the shortfall is the environment rather than our code: full-page admission
   is absent (M2), phantoms still read the leaf, the fixed-page pcache is still duplicated
   alongside the ring, and the workload differs from the paper's in four ways (§2.6).  `../bf-tree` uses direct I/O precisely so a miss costs a device read.  Two
   cache-retention experiments were built, measured and reverted for this reason — the
   copy-on-access region *without* the REF-bit discard measured **+1.2 points of hit rate for
   −3.6% ops**, and a bulk mini-page copy fared no better.  The discard is what is supposed to
   make the copy pay for itself, by shrinking the page as it relocates; that pairing is what
   `c99c040` landed and what is still unmeasured.

### 2.5 Findings closed, so nobody re-opens them

* **Record-size cliff** — explained and fixed: `aSizeClass` was filled descending and scanned
  ascending, so every mini-page became 4096 B.  3x more records cached; hit rate 22.7% → 50.4%.
* **`negative_read` 4.5x slower** — did not reproduce; a stale-binary artefact.
* **"The ring reclaims no space from freed blocks"** — retired by the same size-class fix.  The
  free list is correct and is consulted first, exactly like `circular_buffer/mod.rs:539`.
* **"Concurrent reads race on a global cache"** — false; it read dead code.  The cache is
  **per pager** (`pager.c`, `sqlite3PagerOpenBfCache`).  The real problem is the opposite: N
  connections allocate N independent rings.  See S1.
* **Hit rate is admission, not eviction** (at default ring sizes) — the ring almost never
  evicts; hit rate is limited by promotion admission and grows with warmup.
* **`evictCallback` ignored `pEvictProtect`** — fixed 2026-09-21.  The upgrade and compaction
  paths in `sqlite3BfRecordWrite` set that field before their evict-and-retry so the sweep
  cannot take the slab they are copying *from*; the sweep never looked at it, and only the
  copy-on-access path (`bf_cache.c:739`) ever did.  The failure is silent data loss, not a
  wasted copy: the sweep unlinks a CLEAN mini-page with `locType = BF_LOC_NULL`, the caller
  re-points `pEntry->pPage` **without restoring `locType`**, and every later
  `sqlite3BfRecordRead` on that pgno returns `BF_NOT_FOUND` at its `locType` check — the
  record is present and invisible.  Observed directly: `sqlite3BfRecordWrite` returning
  `BF_OK` and `sqlite3BfRecordRead` returning `BF_NOT_FOUND` for the same leaf and key one
  instruction apart, and one lost `INSERT` in a cross-table dump diff against stock.
  Fixed at the root (the sweep refuses a protected slab) plus both re-point sites now writing
  `locType` and `pPage` together.

  **Reachability is UNPROVEN, and an earlier claim here that it was reachable without M1 was
  wrong.**  A binary with the fix reverted passes the original repro, the whole of
  `stress_xtable.sh`, and a read-then-write workload built specifically to produce the state,
  as long as M1's same-leaf guard is in place.  The only demonstrated trigger is flushing a
  leaf and immediately buffering into it, which is M1's stall drain and nothing else in the
  tree.  So the fix makes a declared invariant true and is cheap, but it is **defensive** —
  treat it as closing a latent defect, not a live corruption.
* **Mid-session `PRAGMA wal_checkpoint` corruption** — fixed 2026-09-15; BF record frames
  occupied a wal-index slot without `walIndexAppend`, so nothing zeroed the hash block after a
  log restart.  `gen_stress.py` now issues checkpoints.

### 2.6 Why the read win is small here: the configuration, quantified

This is the arithmetic behind "why don't we stand out on zipf".  It is not one missing
feature; it is a configuration in which the mechanism has little room to pay.  It is the
rationale for **H0**.  H0's harness work has mostly landed; **H2's exact-shape warmup proof**
remains the gate before mechanism results are publishable.

**Our workload is not the paper's** (`benchmark/src/bench_bftree.rs` and `common.rs`, against
`bench/harness/configs/steady.json`):

| | reference (`bench_bftree.toml`) | ours (`steady.json`) |
|---|---|---|
| record | key 16 B, **value = the key** → ~32 B | key + **100 B value** → ~116 B |
| zipf | `rand_distr::Zipf` rank used **directly as the key** — hot keys contiguous | **scrambled** through FNV (`bfbench.c:610`) — hot keys scattered |
| cache : data | 1 GiB : 3.2 GB ≈ **30%** | 256 MiB : 6.8 GB ≈ **3.8%** |
| threads | **30** | **1** |

Each row independently shrinks the effect.  Record size alone is 3.6x: a 32 B record against
a 4 KiB leaf is a ~128x memory-amplification argument; a 116 B record is ~35x.  Scrambling is
why our mini-pages hold **1.26 records each** (`live_mini_pages` 414,574 vs `cached_records`
522,780) — we pay a header, meta and size-class round-up per *single* record.

This cuts both ways and the honest report keeps both arms: YCSB scrambles, so our config is
the more conservative one, and a mechanism that needs 32 B records and clustered hot keys to
win is a *finding*, not a failure.  What is not defensible is reporting only the adversarial
config while citing the paper's numbers as the target.

**The per-record cost of the ring is the capacity limit.**
`mini_page_bytes / cached_records` = **250 B to cache a 116 B record**.  A 128 MiB ring at
250 B/record holds the ~522 k records we measured, against stock's ~65 k cached leaf pages —
and **8x the hot-set coverage buys ~12 points of hit rate**, because zipf 0.9 over 60 M items
has a fat tail.

### 2.7 Derived size classes: a capacity result, not yet a throughput result

`sqlite3BfInitSizeClasses` implements the reference's derivation (`tree.rs:222-250`):
`class(k) = 2^k * (base + sizeof(BfKVMeta)) + sizeof(BfMiniPage)`, cache-line aligned.  It is
the single definition feeding both the `BfFreeList` and `BfCache` copies of the ladder, which
were duplicated — a disagreement between them would file a block under one class and hand it
back as another.

The base is `PRAGMA bf_min_record`, default 64.  It **has to be configuration**, and the
reason is measured.  At a fixed base of 64, 4M rows under a 16 MiB ring:

| value_len | recs/page | B/record | cached |
|---|---|---|---|
| 32 | 5.4 | −2.5% | +1.4% |
| 64 | 2.3 | −12% | +11.7% |
| 100 | 1.5 | **−23.6%** | **+27.7%** |
| 200 | 1.2 | **+23.6%** | **−18.6%** |

A single fixed base is a 28% capacity win on one workload and a 19% capacity loss on another.
Shipping that as "the faithful ladder" would tune the engine for our own benchmark and
penalise the replication — backwards for a change justified by fidelity.  The v200 row is why
this is known: it was included as a falsification test and it fired, within 1.4 points of the
predicted size.

**But "set it to the record size" is NOT the rule.**

| dataset | old ladder | base 64 | base = record size |
|---|---|---|---|
| v100 (116 B record) | 240 | **182** | 211 |
| v200 (216 B record) | 263 | 325 | **262** |

v100 is *better* at base 64 than at its own record size of 108, while v200 is far better at
208.  The relation is not monotonic, and the v100 case shows up as a change in mini-page
**occupancy** (1.75 vs 1.57 records/page) rather than in class selection, which the class
arithmetic does not explain.  Unknown mechanism; measure per workload rather than computing
the base.

Caveat: throughput moved 2–3% at most, and on the larger-than-memory shape the warmup sweep
showed 20% more cached records buying *nothing* in hit rate.  **Judge this on `B/record`, and
expect it to matter only where capacity binds** — at 16 MiB / 4M rows it does (hit rate +0.8
pts at v100); at 256 MiB / 60M rows it does not.

Provenance correction (2026-09-21): an earlier version of this argued that the reference
"sets `cb_min_record_size` per workload".  **It does not** — `config.rs:27` sets
`DEFAULT_MIN_RECORD_SIZE = 4` and nothing in `benchmark/` or `dev/` overrides it, including
the configs that produced the paper's numbers.  Our 64 is OUR tuned value.  The measurements
stand; only the appeal to the reference's authority was false, and it was doing real work in
the argument.  **Whether base 4 beats base 64 for us is an open question** (H1a), not an
assumption in either direction.

## 3. What is implemented, and where it stops

Each line is verified against source at `b0026ba` + the dirty tree, 2026-09-21.

### 3.1 Read / cache path

`INSERT`, `DELETE`, `CACHE` and `PHANTOM` mini-page records · per-leaf mapping with canonical
rowid keys · point lookup through mini-pages · a clean-hit descent shortcut that can avoid
loading the leaf · configurable read promotion · forward and reverse merge scans · tombstone
suppression and reinsert-over-tombstone · merged `Count` · separate page-cache and
record-cache counters · dynamic pcache hash resizing · mini-page compaction under write
pressure · derived size classes (`PRAGMA bf_min_record`) · copy-on-access second-chance region
(`PRAGMA bf_copy_on_access`) · REF-based cold-record shedding during that copy.

Stops at:

* a cached `PHANTOM` does not short-circuit descent early enough to avoid the first leaf
  load — negative caching preserves semantics, not the I/O win;
* copy-on-access relocates **clean** mini-pages only, and only after a served point hit;
* upgrade-time cold shedding is compile-time opt-in (`SQLITE_BF_UPGRADE_SHED`,
  `bf_cache.c:929`), default off;
* SQLite's fixed page cache stays resident beside the ring, diluting the density advantage
  that is the whole larger-than-memory argument.

### 3.2 Write / WAL path

Physiological record batches inside SQLite's WAL stream · write-back rowid inserts and
deletes · dirty/unlogged lists so commit does not walk the whole map · WAL payload v2 records
both target leaf and owning table root · a recovery-time pgno→ops index retaining that root ·
transaction grouping · checkpoint-time materialisation into page-image frames · record/page
frame and cache counters.

**Replay ordering and rollback, as of 2026-09-24 (payload v3, uncommitted):**

* **`BFWAL_OP_CLEAR`.**  Every successful mini-page flush in WAL mode records its leaf
  (`bfNoteFlushed`, `bf_btree.c`); the commit carrying the flush's page images logs a CLEAR per
  leaf *ahead of* its own dirty records (`bfLogClears`), including the checkpoint's forced-flush
  commit (`sqlite3BfBtreeLogFlushMarks`).  Replay starts each leaf after its last CLEAR
  (`bfReplayOnePage`, `bf_cache.c`).  A first design inferred supersession from page images
  instead and was broken by the crash oracle (§9): a flush writes a leaf's records wherever
  their keys live *now*, which after a split is another leaf.
* **Every indexed op carries its WAL frame number.**  Ops past `mxFrame` are the torn tail of a
  crashed commit and are pruned after recovery (`walIndexRecover`); at a rollback they are
  committed group batches a spill wrote and are kept, then pruned before any frame number can
  be reused (`sqlite3WalBfPrune`).  `pBfWal` is cleared at log restart and pruned at savepoint
  undo.
* **ROLLBACK rebuilds, it does not empty.**  `sqlite3BfBtreeRollbackRehydrate`: clear the cache,
  then replay (1) the WAL's ops, (2) payloads staged in the rolled-back transaction, (3) the
  open group batch — for a full ROLLBACK and for `ROLLBACK TO` the savepoint that began the
  transaction (`iSavepoint<0`).  Records from (1) are marked logged again unless the rollback
  discarded frames carrying some; (2) and (3) are re-logged by the next commit.  A rollback of
  a read transaction touches nothing.  Cost: O(ops in the WAL) per write-transaction rollback.
  **Unmeasured.**
* **Group commit defers only record-only commits.**  A commit that dirtied pages, or carries a
  CLEAR, stages the whole open batch with it (`sqlite3PagerBfHasDirty`).
* **wal-index**: `walFrames` clears a dead writer's stale hash entries *before* writing when
  any slot it is about to fill holds one, because record frames leave holes that defeat
  `walIndexAppend`'s lazy cleanup (`bench/torn_tail_repro.sh`).
* **Reverse range seeks merge** (`bfMergeSeekRev`, `btree.c`).  They used to fall back to a
  flush that a read transaction refuses, so `WHERE id<=K ORDER BY id DESC` skipped buffered rows.

These are correctness mechanisms, and they deliberately have **no off switch** — disabling any
of them re-enables a measured data-loss bug.  Each has a counter in `PRAGMA bf_cache_stats`
(`replay_applied`, `replay_superseded`, `replay_torn`, `replay_dropped`, `rollback_rehydrate`,
`clear_logged`); `replay_dropped` must stay 0.

Stops at:

* **existing-row UPDATE is buffered (D3, 2026-09-29).**  An overwrite of a row with a base
  cell becomes a `BFOP_INSERT` upsert on its leaf that SHADOWS the base cell; the point seek's
  exact-match exit parks on the record (`btreeBfParkOnMini`, counter `shadow_serves`), the merge
  scans already let it win, and the flush's `sqlite3BtreeInsert` overwrites the base cell.
  Declined, as before: `BTREE_SAVEPOSITION` (index-driven multi-row UPDATE), preformat,
  zero-extended and overflow-sized values (`update_fallbacks`).  Update commits now emit 1 record
  frame and 0 page frames (tripwire).
* **dirty mini-pages cannot be evicted.**  `evictCallback` (`bf_cache.c:1148-1169`) returns
  `BF_ERROR` on a dirty mini-page rather than merging it to base.
* checkpoint materialises cached records into page-image frames before normal backfill; it
  does not replay record frames directly to their target pages.
* **`bf_group_commit=N` is bounded deferred durability, not group commit.**  The first N−1
  *record-only* commits increment `nDeferred` and return **without staging anything**, so a
  crash loses acknowledged transactions in the open group.  This contradicts §4.2's locked
  decision ("group commit, ~1 ms, paper-faithful"), which specifies a shared flush every
  committer *waits* for.  Resolving that contradiction is item **D2**.  (Until 2026-09-24 it also
  deferred the records of commits that wrote pages, tearing those transactions on a crash;
  fixed, see D1.)

### 3.3 Reference parity matrix

| mechanism | status | the difference |
|---|---|---|
| record op types, sorted mini-pages | high | ours are deltas beside fixed pages, not the native leaf representation |
| circular ring + allocation state machine | high, under single-writer | plain transitions replace concurrent CAS |
| physiological record logging | conceptually high | inside SQLite's WAL rather than the reference's compact WAL |
| REF marking | partial | we mark exact hits; the reference marks the lower-bound candidate before the equality test (`leaf_node.rs:1658`) |
| copy-on-access region | partial | clean mini-pages, successful point hits only |
| cold-record discard | partial | copy-on-access matches; size-upgrade discard is default-off |
| size-class derivation | partial | seven classes, 4096 B ceiling, base 64 vs the reference's default 4 |
| free list | partial | class direction now matches (`b0026ba`); stale-chain handling is weaker |
| point lookup | good, within rowid scope | unified pool since 2026-10-06: leaves cached only in the ring, interior pages resident outside the budget, as the reference |
| negative caching | partial | phantom does not avoid the initial leaf read |
| forward/reverse scan | semantically good | the reference uses promotion and full-page retention differently |
| **dirty eviction / merge** | **missing** | the dirty FIFO head refuses eviction |
| full-page / gap cache (`BF_LOC_FULL`) | **read side done** (M2, `2698253`) | mini-page growth trigger + scan promotion; **write side done** 2026-12-22 (M2a: leaf copied whole after a merge-on-full) |
| separate scan promotion | **done** (M3, `89ccce2`) | per leaf, full pages only, as `range_scan.rs` |
| eviction batching | **done** (M4, `a23720e` + `6e062a0`) | 1 KiB / 10 entries, alloc retried until it fits |
| **general UPDATE buffering** | **done 2026-09-29** (single-row; SAVEPOSITION declined) | see §3.2, D3 |
| native mini/base split | deliberately absent | SQLite materialises and balances fixed pages |
| shared reader buffer pool | missing | one `BfCache` per pager (`pager.c:4259-4269`) |
| concurrent readers | missing | `BfCache.mutex` is allocated (`bf_cache.c:217`) and the `bfCacheEnter`/`bfCacheLeave` macros exist (`bf_cache.h:637-641`), but **have zero call sites**.  Scaffold only — do not read it as locking. |
| direct I/O / io_uring | deliberately absent | the primary environment mismatch for reads |
| CPR snapshot | deliberately absent | replaced by the WAL/checkpoint design |
| write concurrency | deliberately absent | `BtShared` single-writer stays |

### 3.4 Ablation switches present in source

`SQLITE_BF_NO_MERGE_SCAN`, `SQLITE_BF_NO_WRITEBACK_DELETE`, `SQLITE_BF_NO_DESCENT_SHORTCUT`,
`SQLITE_BF_NO_MINIPAGE_COMPACT`, `SQLITE_BF_NO_COPY_ON_ACCESS`, `SQLITE_BF_NO_DIRTYLIST`,
`SQLITE_BF_NO_UNLOGLIST`, `SQLITE_BF_NO_DROPCLEAN`, `SQLITE_BF_NO_MAXROWID`,
`SQLITE_BF_NO_UPDATE_BUFFER` (D3a; D3-core's shadow serve is correctness and has no switch),
`SQLITE_BF_NO_BLIND_INSERT` (D3b),
`SQLITE_BF_NO_WRITE_SERVE` (D3c, 2026-12-22), `SQLITE_BF_NO_WRITE_FULL_PAGE` (M2a, 2026-12-22),
`SQLITE_BF_UPGRADE_SHED` (opt-**in**).  All `NO_` switches default off, i.e. the feature is on.

PRAGMAs (authoritative list: `tool/mkpragmatab.tcl:410-436`): `bf_cache` (enable),
`bf_cache_size`, `bf_cache_stats`, `bf_promotion_rate`, `bf_group_commit`, `bf_min_record`,
`bf_copy_on_access`.

**Ordering matters, in three rules, and every one of them fails silently.**  A knob that reads
back correctly but has no effect is almost always this.  Issue them in exactly this order:

1. **`PRAGMA bf_cache` — before anything creates a pager.**  It is the one *global* setting:
   enabling it calls `sqlite3_config(SQLITE_CONFIG_PCACHE2, &bfMethods)` (`bf_cache.c:673`),
   which by SQLite's own contract affects only pcaches created **afterwards**.  Get this one
   late and the run has no record cache at all while still reporting plausible numbers.
2. **Then `PRAGMA journal_mode`, then the per-cache settings.**  `bf_cache_size`,
   `bf_min_record`, `bf_promotion_rate`, `bf_group_commit` and `bf_copy_on_access` all reach
   into *this connection's* `BfCache` (`bf_btree.c:724`, `:753`, `:776`), and `journal_mode`
   reopens the pager and drops anything configured before it.  (Correction 2026-09-24: `bf_copy_on_access`
   is the exception — a global the ring re-reads at every (re)initialisation, so it is
   order-free; H1b.)
3. **`bf_min_record` after `bf_cache_size`.**  Setting it rebuilds the size-class ladder by
   dropping every mapping and reinitialising the ring at its *current* capacity, so it must see
   the capacity the run actually wants (`bfbench.c:875-877`).  The reverse order silently builds
   a ladder for the wrong ring.

`bench/harness/bfbench.c:852-880` implements all three; `bench/harness/README.md:92-96`
documents the first two.

## 4. The design, and what is locked

### 4.1 The insight that drives everything

Bf-Tree's wins come from the **mini-page buffer pool, not from durability**.  The paper's
headline numbers (6x write, 2x point, 2.5x scan) run with **direct I/O, fsync and WAL
disabled** — durability is *"orthogonal to the core design… disabled for all baselines."*

Two consequences the whole project rests on:

* the **write** win needs the file-format change (commit persists a small record, not a
  4 KiB page) *and* group commit;
* the **read/scan** wins need no format change at all — just the buffer pool, measured on a
  larger-than-RAM dataset.  On an OS-page-cache-dominated box there is little to win,
  because an avoided miss is usually a page-cache hit rather than a device read.

Durability in the paper (§5.7) is **one ARIES-style physiological redo WAL**: before a write
commits it appends a log entry — *"points to a page on disk and describes an operation"* —
and waits for the flush (log full, or a 1 ms interval).  Group commit, not per-commit fsync.
Checkpointing is async WAL replay; recovery is rebuild-then-replay.

### 4.2 Locked decisions

* **One** record-granular **physiological WAL**, extending SQLite's own WAL with a record
  frame kind. BF rowid-table leaf mutations log as `[leafPgno, rootPgno, op, key, val]`;
  everything else
  (schema, secondary indexes, overflow, freelist, splits) stays page-image frames.  One log,
  one recovery walk.  No sidecar, no cross-log atomicity.
* **Configurable durability**: group commit *and* strict per-commit fsync via
  `PRAGMA synchronous`.  Measure both — the trade-off is a thesis result.
  **Amended by owner decision, 2026-09-24 (D2):** the durable, paper-faithful mode is
  `bf_deferred_commit` ≤ 1 — every commit's records reach the OS before it returns, as in the
  reference — with `PRAGMA synchronous=FULL` adding an fsync.  `bf_deferred_commit=N>1` (old
  name `bf_group_commit`, kept as an alias) is **bounded deferred durability**, named as such:
  up to N−1 acknowledged commits may be lost even to a process crash.  A reference-style
  waiting group commit is not built: it only pays with concurrent committers, which a
  single-writer engine does not have.
* **Single writer.**  `BtShared` serialization stays; a documented non-transfer.  Read
  concurrency is in scope (item **S1**).
* **v1 scope**: rowid tables, primary B-tree only.  Secondary indexes stay write-through.
* **No on-disk compatibility requirement.**  Byte-identical `.dump` against stock is a
  convenient oracle, not a goal.  A physiological-WAL database already needs a BF-aware
  reader.

### 4.3 Target architecture

**Write path.** Insert/delete on a BF rowid table → mini-page in the ring → append a
physiological record to the WAL.  Base leaf pages are **not** written at commit; they are
written lazily at eviction and at checkpoint.  Commit appends a commit marker and flushes per
the durability mode.

**WAL frame format.** Frames stay page-size (preserving `walFrameOffset` arithmetic and
checksums).  A frame *kind* flag marks a **record-batch frame** packing
`[leafPgno u32][rootPgno u32][op u8][keyLen varint][valLen varint][key][val]…`
up to page size.  Commit frames
still carry `nTruncate`.  Keys use the canonical 8-byte big-endian `bfEncodeRowid`.

**Read path / wal-index.** A reader reconstructs page P as: latest page image of P (file or
WAL) **+** in-order replay of record ops targeting P from later record frames, up to the
reader's `mxFrame`.  An in-memory `pgno → [(frame, offset)…]` index is built during wal-index
construction.  The mini-page cache absorbs most of this in steady state.

**Checkpoint (= the paper's async replay) — TARGET, not current behaviour.** Page-image frames
apply by pgno; a record-batch frame applies by loading its target page, re-applying its ops,
writing it back.  **The code does something else:** `bfCheckpointMaterialize()` turns cached
records into page-image frames ahead of normal backfill (§3.2).  Which of the two is the
intended architecture is an open decision, deferred to D1's evidence — the trade is paper
fidelity and fewer written bytes against keeping SQLite's backfill as the single base-page
writer, which is a real asset for a fork whose top gate is a byte-identical `.dump`.  It is also
measurable: materialisation is what puts inserts at 2.58 page frames/commit under
auto-checkpoint.

**Recovery.** SQLite's normal recovery rebuilds structure from the database file (the paper's
step 1); WAL recovery then replays to the last commit marker, record frames included (step 2).

**Rollback / savepoints.** The uncommitted WAL tail is discarded as today, and the BF cache
drops the matching dirty records.  Savepoints record the WAL frame position.  Simpler than the
v1 fork, because records were never applied to base pages.

### 4.4 Verified reference citations — audited 2026-09-21, do not redo

Every `*.rs:NNN` citation in the planning documents, in `CLAUDE.md` and in `src/` was checked
against `../bf-tree`, on the rule that *a performance change must be justified by the
reference, so the comparison stays clean*.  Of the twenty claims in the original audit, **17 were
correct and 3 wrong** — and all three wrong ones were in prose doing argumentative work,
which is the dangerous kind.  The table below adds the write-path citations from the
perf plan, checked the same way.

| claim | verdict |
|---|---|
| `tree.rs:222-250` size-class derivation `2^k*(base+meta)+header`, cache-line aligned | **correct** (it also de-duplicates equal classes; our port should too) |
| `tree.rs:1012` `TARGET_EVICT_SIZE = 1024` + retry cap | **correct** — cap is 10, and it counts BYTES |
| `leaf_node.rs:1528` `discard_cold_cache && op.is_cache() && !is_referenced()` | **correct** |
| `leaf_node.rs:1658` REF set on read, before the absent test | **correct** |
| `mini_page_op.rs:744` upgrade copies with `discard_cold_cache = true` | **correct** |
| `mini_page_op.rs:151` / `storage.rs:332` copy-on-access to tail | **correct** |
| `circular_buffer/mod.rs:429` threshold `capacity * (1 - ratio)` | **correct** |
| `circular_buffer/mod.rs:539` the ring tries the free list first | **correct** (ours does too) |
| `config.rs:38` `scan_promotion_rate` distinct from read | **correct** |
| `config.rs:47` `cb_copy_on_access_ratio` | **correct** |
| `config.rs:155` `write_load_full_page` default true | **correct** |
| `wal/mod.rs:196` `Wal::append_and_wait` copies one `write_op` into a shared buffer and waits for its LSN; a background thread flushes | **correct** — cost per mutation is O(1); nothing walks a dirty set |
| `mini_page_op.rs:474` an insert never reads the base page: a leaf at `PageLocation::Base(offset)` gets a newly allocated mini-page with `next_level = offset` and the record written blind | **correct** — the base page is read only for the root leaf, for CPR snapshots, and when merging back |
| `leaf_node.rs:1713` `new_size_if_upgrade` returns `None`, the caller merges and then promotes to a full page | **correct** |
| `OpType::is_cache()` = `Cache` or `Phantom` | **correct** |
| *"64 is the reference's `cb_min_record_size` default"* | **WRONG** — it is **4** (`config.rs:27`), never overridden in `benchmark/` or `dev/` |
| *"its benchmark sets `min_record` per workload"* | **WRONG** — nothing sets it.  Still live in `src/bf_config.c:78-79`; filed under H1a |
| *"a mini-page past 2 KB merges with its leaf"* | **WRONG** — 2048 is marked `// Deprecated`; the bound is derived and the trigger is different (M2) |

Two structural differences that were not claims at all, and matter more than the citations:

* **Free-list class order.**  The reference keeps the tree's ladder ASCENDING and the free
  list's copy DESCENDING on purpose (`freelist.rs:106`, `size_classes.reverse()`), with an
  explicit index mapping (`:125`).  Unifying ours to one ascending array was fine, but
  `bfFreeListAdd` then filed a block under the smallest class **≥** its size, where the
  reference files under the largest class **≤** its size (`:112`, `:152`).  Ours was the
  **unsafe** direction: a block filed under a class larger than itself can be handed to a
  request that overflows it — harmless only because every `sqlite3BfCircularBufferAlloc` call
  site passes an exact class size.  **Fixed** in `b0026ba`.
* **Full-page cache is a MODE on the read path**, not an addition.  See M2.

**There is no per-commit cache sweep in the reference at all** — Bf-Tree has no pager and no
`xTruncate` hook, so the `bfCacheTruncate` cost (once 50% of write cycles) was 100%
integration overhead we added; SQLite's own `pcache1TruncateUnsafe` showed the cheap way, and
that is what `e6d399e` did.  Likewise nothing in the reference walks a dirty set at commit.

**Method note for the next audit: check the CALL GRAPH, not just that the cited line says
what it is said to say.**  `Consolidate` was cited correctly and was still unreachable, and
`BfCache.mutex` is allocated by code that never enters it.

## 5. The backlog — one ordered list

Prefixes are stable: **V** validation gate, **D** durability/correctness, **M** mechanism
(reference parity), **H** harness/measurement, **S** structural project.  Each item names the
merged documents it came from, so nothing is silently dropped.

Three ordering rules override personal preference:

* **Correctness before capacity before speed.**  A mechanism measured on an ungated tree is
  measured on nothing.
* **Rank by measured headroom, not by how large the gap looks in the parity matrix.**  M1 was
  ranked the top gap on the strength of a code reading — `evictCallback` refuses dirty pages,
  therefore the ring stalls.  It does not: the fallback path already flushes the table, and
  M1 rescued 2 inserts in 58,244.  An item earns its rank from a counter, and the cheapest
  way to get that counter is often to build the mechanism behind a switch and look.
* **No feature is evaluated before the comparison is fair.**  The premise of the old Stage A
  stands: the budget arithmetic (A1, **done** — `runner.py:222-270`, `split_memory()` rounds the ring up
  and raises the total, verified) and the workload shape (H0) decide whether any M item has
  room to pay.

**Current ranking, after the M1 measurement (2026-09-21).**  The items with measured headroom
are the write path and the unswept retention knobs, not the eviction machinery:

0. **D1's post-recovery tree corruption — FIXED 2026-09-22.** WAL payload v1 omitted the
   table root, so recovery treated a leaf as a root; the first replay split nested a new tree
   below the real one. Payload v2 persists and restores `rootPgno`; `recover_repro.sh` is clean
   at 250 and 2000 rows in all three checkpoint orders.
0b. **Eight more D1 correctness bugs — FIXED 2026-09-24, UNCOMMITTED** (several were
   committed-data loss on ordinary SQL; see D1).  Committing them is the next action once the gate in §9 is
   green; nothing downstream is quotable on a tree that loses rows on `ROLLBACK`.
0c. **H7 — direct-I/O measurement VFS** (owner, 2026-10-01): next, now that the gate is green.
   It is what makes every read number in this plan priceable; P1's preview port waits for it.
1. **D1 / D2** — the remaining durability contracts. Nothing downstream is quotable until an
   acknowledged commit means something definite.
2. ~~**H1b**~~ — **DONE 2026-09-24**: retention is not the constraint (see the H1b item).
3. ~~**D3-core → D3a**~~ — **DONE 2026-09-29** (see the items); measure at the D letter gate.
4. **H0 / H2** — update and scan arms at the paper shape, and a warmup floor per arm.
5. **M2** — full-page cache, the last absent mechanism with real upside, but it needs H0's
   contiguous-zipf arm to be judged fairly.
6. **D3b, D4, M3, M4** — narrower.
7. **S1** — still a project, still last.

**M1 is done and is NOT in this ranking** — see its entry below the active items.

---

### V0 — gate the current working tree — **DONE 2026-09-21, committed `f5f09dd`**
*From: handoff P0/B0.*  All binaries were rebuilt first; the ones on disk predated the sweep,
and stale binaries have produced false findings here before.  The sweep compiled with zero
warnings in all three configurations, which is itself evidence about a −653-line deletion.

| gate | outcome |
|---|---|
| `stress.sh` | ALL CLEAN 54/54 |
| `stress_buf.sh` | ALL CLEAN 216/216 |
| `BF_CACHE_SIZE=262144 stress_buf.sh` | ALL CLEAN 216/216 |
| `bench/ring_repro.sh` | OK, ring cycled without crashing |
| `BF_GROUP=8 stress_buf.sh` | 27/216, 0 failures — **STOPPED EARLY** at the owner's request |
| `BF_PROMOTION=100 stress_buf.sh` | **NOT RUN**, same reason |

The cycling-ring run is the one that carries weight: measured on the same shape it produced
515,664 evictions and 827,552 upgrades, so the eviction, free-list and upgrade paths this
diff touches actually executed.  A green suite at the default ring size would have proven
nothing about them.

- [ ] owed: full `BF_GROUP=8` and `BF_PROMOTION=100` runs
- [x] owed: `bench/ring_repro.sh` under a `SQLITE_DEBUG` build — DONE 2026-10-12, clean

> Process note, recorded because the rule was in this file at the time: the V0 item said
> *"do not commit unless the user explicitly asks"*.  The sweep and the plan consolidation
> were committed (`f5f09dd`, `bd338af`) on the strength of a "do it now" that answered a
> message proposing exactly that, which is an authorisation but not an explicit one.  Both
> are plain reverts if the owner disagrees.

### D1 — recovery and checkpoint ownership — **EIGHT MORE BUGS FOUND AND FIXED 2026-09-24 (UNCOMMITTED); CHECKPOINT DECISION OPEN**
*From: handoff P1a.*  Source: `bf_cache.c` (`bfReplayOnePage`, `sqlite3BfCacheReplayWal`),
`btree.c` (`bfCheckpointMaterialize`), `bf_btree.c` (`bfTagLeafRoot`), `wal.c`.
Repro: **`sh bench/recover_repro.sh`** (its header carries the full evidence).

> **BF crash recovery leaves a structurally corrupt B-tree.**  After SIGKILL with committed
> record frames still in the WAL, `PRAGMA integrity_check` reports
> *"Tree 2 page 2 cell 24: Child page depth differs"*.
>
> Three controls make it ours, and narrow it:
> * every committed row is present and readable — the count is exact — so this is a
>   **tree-shape defect, not data loss**;
> * **stock SQLite under the identical crash pattern is clean** in all three scenarios;
> * the same workload with a **clean close is clean**, in-session and on reopen, so the crash
>   is necessary;
> * correction after tracing: explicit checkpoint materialisation performs the bad split;
>   the earlier “before checkpoint” chronology mistook implicit materialisation for pure recovery.
>
> Root cause: BF WAL v1 stored only the target leaf. Recovery-created mini-pages therefore
> defaulted `rootPgno` to that leaf. For the 250-row reproducer checkpoint opened its replay
> cursor with `pgnoRoot=5` although the table root was page 2. Row 246 split page 5 into a new
> root over pages 6/7 while page 5 remained a child of page 2, exactly producing differing
> child depths. The earlier conclusion that the leaf→root gap was unrelated was false because
> it checked row survival, not structure.
>
> Fix: BF WAL payload v2 logs `[leafPgno, rootPgno, op, key, val]`; the recovery index retains
> the root and `bfReplayOnePage` restores it onto the mini-page. The 250- and 2000-row crash
> reproducers pass all three checkpoint orders.

**2026-09-24: eight more, found by `bench/crash_oracle.py` and `bench/gen_rollback_stress.py`.**
Every one was in committed code and invisible to every existing oracle.  Each has a
reproducer that fails on the session-start binary and passes on the fixed one.

| # | bug | severity | reproducer | fix |
|---|---|---|---|---|
| 1 | **any full ROLLBACK destroyed committed buffered rows** — `sqlite3BtreeRollback` emptied the record cache; `BEGIN;ROLLBACK` with no writes, a failed `COMMIT`, or an autocommit statement failing a constraint was enough.  Rows vanished at once and for good at the next clean close | **committed-data loss** | 3 rows committed, `BEGIN;ROLLBACK`, reopen → 1 row (the oracles never ran a full ROLLBACK, only `ROLLBACK TO`) | `sqlite3BfBtreeRollbackRehydrate` rebuilds the cache from the log; read-txn rollback touches nothing |
| 2 | **recovery replayed ops a flush had already put in base** — an UPDATE/DELETE that reached base through the page path came undone at the next checkpoint; `count(*)` double-counted in between | **committed-data loss** after a crash | buffered rows, a bulk insert that flushes them, page-path UPDATE + DELETE, SIGKILL → update reverted, deleted row back, count 2924 for 2903 | `BFWAL_OP_CLEAR` (payload v3), §3.2 |
| 3 | **recovery replayed the record frames of a torn commit** | atomicity after a crash | `bench/torn_tail_repro.sh` on the old binary: 420 rows for 400 | ops carry their frame; prune past `mxFrame` |
| 4 | **group commit deferred the records of a commit that also wrote pages** — a crash kept the page half ("wrong # of entries in index") | atomicity, group mode | `BF_GROUP=8 crash_oracle.py`: 22/40 failed | defer only record-only commits |
| 5 | **a torn tail whose first frame is a record frame** made the next write delete its own wal-index entry; a checkpoint then backfilled a stale page 1 ("invalid page number 151") | file corruption after a crash | `bench/torn_tail_repro.sh` (deterministic; fails without the fix) | stale-slot probe before `walFrames` writes |
| 6 | **reverse range seeks skipped buffered rows** under a read transaction — `WHERE id<=K ORDER BY id DESC` | wrong query results | 2 autocommit inserts, `id<=239 DESC` → only 6 | `bfMergeSeekRev` |
| 7 | **`ROLLBACK TO` the savepoint that began the transaction destroyed committed buffered rows** — it is `sqlite3BtreeSavepoint(ROLLBACK, -1)`, no pager savepoint was ever opened for it, so the flush-before-savepoint invariant never ran, and the cache was emptied | **committed-data loss** (WAL) | `INSERT … 412; SAVEPOINT s1; INSERT INTO u …; ROLLBACK TO s1;` → 412 gone | treat `iSavepoint<0` as a full rollback: rehydrate |
| 8 | **an UPDATE with `BTREE_SAVEPOSITION` of a row still in the mini-page** (e.g. driven through an index) took the same-size overwrite on a cursor serving the row from a scratch buffer → `SQLITE_CORRUPT` | statement fails ("malformed") | 2 inserts into an indexed table, `UPDATE u SET b='' WHERE a=30` | materialise + re-seek whenever `bfOnMini` survives the write-back block |

Found along the way and **not** fixed: `PRAGMA integrity_check` *inside* a write transaction with
buffered rows reports `wrong # of entries in index` (its physical cell count does not see
buffered rows; queries do, and it is clean once the transaction ends) — a false positive, both
journal modes, pre-existing.  And the buffered max-rowid is monotonic (`bf_cache.h`,
"never cleared"), so after a rollback or a delete of the top rows BF assigns larger rowids than
stock — documented as allowed, observable, not data loss; and `bfReplayOnePage`'s old claim that
a refused (`BF_FULL`) op "is re-applied at the next checkpoint from the base path" is false —
nothing reads record frames at checkpoint — so a refusal is now counted (`replay_dropped`).

My own first attempt at #2 (supersede an op when a newer *page image* of its leaf exists, plus
two flushes to keep that exact) was wrong twice over: a one-leaf flush rebalanced dirty siblings
and a scan returned rows out of order, and even with whole-table flushes the crash oracle found a
lost update, because a flush can land a leaf's records on another leaf.  CLEAR replaced the
design.  A third mistake of mine: resetting the flushed-leaf list on *every* cache clear, which
includes a savepoint rollback whose pre-savepoint flushes survive; the next full rollback then
resurrected a pre-flush value.  The list is now reset only by a whole-transaction rollback.  All
three were caught by the new oracles before landing — and the same oracles showed that the
overwrite flush of the first design had been *masking* bug #8.

- [x] **root-cause and fix the post-recovery tree corruption above** — fixed 2026-09-22
- [x] checkpoint immediately after recovery, without first descending the table —
      `recover_repro.sh` scenarios B and C; no rows lost
- [x] persist and restore `rootPgno` across recovery — WAL payload v2; the leaf→root gap was
      the structural defect even though the old row-count-only control showed no loss
- [x] reproduce recovery into a mini-page that reaches `BF_FULL` — DONE 2026-10-12
      (`bench/replay_fit_repro.sh`: 12,000 committed UPDATEs -> 9,661 after recovery into a
      256 KiB ring; fixed `0840996` by sizing the ring for the replay).  Original note: the "re-applied from the base
      path" claim is **false** (2026-09-24); such a refusal loses the record.  Now counted
      (`replay_dropped`); a reproducer that makes it non-zero is still owed
- [x] multiple table roots — `crash_oracle.py` runs four tables, one created mid-stream, one
      with a secondary index (2026-09-24)
- [x] crash during checkpoint; compare against the allowed committed states —
      `crash_oracle.py` mode `killckpt` (2026-09-24)
- [x] full ROLLBACK, torn commits, group commit under crash — bugs 1, 3, 4, 5 above
- [x] crash oracle under `SQLITE_DEBUG` at scale (6 seeds run, §9) and with `BF_PROMOTION=100`
      — DONE 2026-10-12: debug seeds 9-60, debug+ring 30, debug+promo100 30, readfull 30,
      adaptive 30: all clean
- [ ] **decide the checkpoint architecture** (§4.3): direct replay of durable record frames to
      their target pages, or materialisation via `bfCheckpointMaterialize()` as today.  If this
      work finds a state rehydration cannot reconstruct, the question answers itself; otherwise
      it is a design call on the trade named in §4.3, and it is the user's

### D2 — settle the durability contract  *(a live contradiction, not just a gap)*
*From: handoff P1b, and §4.2's locked decision, which current source does not implement.*

**Evidence gathered 2026-09-24 (read this before choosing).**

*What the reference actually does* (`../bf-tree`, audited with citations):
* With its WAL enabled, every insert/delete **blocks until its record is `pwrite()`n** as part
  of a shared batch (`wal/mod.rs:196-229`, `append_and_wait` waits on `flushed_lsn`); a
  background thread flushes every `flush_interval` (default **1 ms**, `config.rs:585`) or when the
  buffer fills.  The committer holds its page write guard while it waits (`tree.rs:997-1000`).
* **No fsync, anywhere on the WAL path** (`mod.rs:72-89`); "durable" means handed to the OS.
* The WAL is **off by default** (`config.rs:55`) and **off for every benchmark**
  (`benchmark/src/wrappers/bf_tree_wrapper.rs:15-43`; the RocksDB baseline sets `disable_wal`).
* Its recovery (`snapshot.rs:1423-1458`) is documented "Incomplete": it replays deletes as inserts,
  ignores LSNs, and its reader expects a tag byte the writer never writes.  No test exercises it.
* There are no transactions: each op is its own record.

*What that means here.*  The reference's batching only pays when several threads commit at
once; a single-threaded committer would wait up to 1 ms for nobody.  Its guarantee — the record
reaches the OS before the commit returns — is exactly our **`bf_group_commit=1`**, which we
already provide, with `PRAGMA synchronous=FULL` adding a real fsync on top (verified: the
record-only commit is refused whenever sector padding could be needed, so an fsync is issued
exactly when stock would issue one).  **`bf_group_commit=N>1` does something the reference never
does: it defers the `write()` itself**, so up to N−1 acknowledged commits are lost even on a
process crash (the crash oracle asserts precisely that bound, `BF_GROUP=8`, 160/160).

*What the deferral buys* (tripwire, NOT QUOTABLE — `wal_write_amp.sh 5000 200 1`, single-row
commits, fixed build): WAL bytes/commit stock 7,581; BF group 1: 4,120 (1.84×); group 8: 515
(14.7×); group 32: 124 (61×).  `synchronous` changes none of these.  **The whole group-mode WAL
saving is the deferral**; a "true" group commit that writes every commit falls back to the group-1
bytes.  The previously quoted "~30× less WAL than stock" is a deferred-durability number.

- [x] choose one and write it down — **(b), owner decision 2026-09-24**, on the evidence above:
      (a) as §4.2 phrased it is not what the reference does, and in a single-writer engine it
      degenerates to `N=1`.  Renamed: `PRAGMA bf_deferred_commit` (alias `bf_group_commit`);
      window documented at the pragma (`bf_config.c`) and the batch (`bf_btree.c`)
- [x] (a)-vs-(b) preference — superseded by the decision above
- [x] crash-boundary tests for every acknowledged commit — **process crash** (SIGKILL):
      `crash_oracle.py` asserts recovery ≥ last acknowledged commit − (N−1)
- [x] the same under **power loss** — `bench/powerloss/` (2026-09-24): a shim VFS keeps an undo
      log of every write since each file's last sync and, at a random I/O event, reverts the
      unsynced writes (all / random subset / torn at 512 B sectors) and dies.  285 runs:

      | synchronous | mode | runs | acknowledged commits lost |
      |---|---|---|---|
      | FULL | durable (`bf_deferred_commit` ≤ 1) | 60 + 45 sector-padded (`PL_PSOW=0`) | **never** |
      | FULL | durable, cycling ring (`bf_cache_size=262144`) | 60 | **never** |
      | FULL | `bf_deferred_commit=8` | 60 | 10 runs, ≤ 2 each — inside the 7-commit window |
      | NORMAL | durable | 60 | every run, up to 30 (NORMAL promises atomicity only) |

      Every run, in every cell, recovered an exact committed prefix with `integrity_check`
      ok, before and after a checkpoint: **no torn transaction and no corruption under any
      loss model**.  The oracle's durability bound is exact, not a heuristic: a commit counts
      as durable iff no file had an unsynced write when it was acknowledged (an earlier
      version counted SYNC lines and was fooled by SQLite's WAL-header sync).
      Not modelled: directory-entry durability (file create/delete) and drive write caches.
- [x] `PRAGMA synchronous` × mode matrix, process crash, 2026-09-24 (`crash_oracle.py` seeds
      101–112 × 4 recovery orders = 48 runs per cell, all 288 passing):

      | synchronous | `bf_deferred_commit` | runs that lost acknowledged commits | max lost |
      |---|---|---|---|
      | OFF / NORMAL / FULL | 1 | 0 / 0 / 0 of 48 | 0 |
      | OFF / NORMAL / FULL | 8 | 9 / 9 / 8 of 48 | 2 (window 7) |

      As a process crash must be, `synchronous` changes nothing; the deferral is the only
      source of loss, and it stays inside its window.  The realised window is smaller than N−1
      because any commit that also writes pages carries the batch with it.  Power-loss
      behaviour per cell is the open box above.

### H0 — make the comparison the paper's comparison
*From: parity plan Stage A (A1, A2, A4).*  **Mostly done already** — verified 2026-09-21, after
this plan initially carried the finished parts forward as open work.

- [x] budget arithmetic (A1) — `runner.py:222-270`, `split_memory()` rounds the ring **up** and
      raises the total, so `budget_bytes` is a floor and every SUT in a cell gets `ring +
      page_floor`
- [x] `paper` dataset — `bench/harness/configs/paper.json` (committed `b46a084`): 100 M records,
      `value_len = 16`, `theta = 0.9`
- [x] `--dist zipf-raw` — `bfbench.c:121` (`DIST_ZIPFRAW`), `:610`, `:1034` (output label),
      `:1193` (flag); both arms exist as `paper_raw` and `paper_scrambled`.  **Keep scrambled
      `zipf` equally reported** — YCSB scrambles, so ours is the more conservative question, and
      both belong in the thesis
- [x] per-record ring cost — `report.py:152` `bf_bytes_per_record`, `:154` `bf_records_per_page`,
      printed beside `cached_records` and `evictions` (`:333-338`)

Still open:

- [ ] **update and scan arms at the paper record shape.**  `paper.json`'s workload is
      `read=100` only; no config combines the paper dataset with an update or scan workload
- [ ] label single-threaded `paper` numbers a **floor** wherever they are reported: they omit
      the queueing effect that is part of why a hit is worth more with 30 readers in flight (S1)

The fairness rule that used to rest on this item now rests on **H2**: `paper.json`'s
`warmup_seconds` is still 420, so the shape is runnable but not yet trustworthy.

### H1a — permit `bf_min_record=4`
*From: handoff P3, parity plan C1.*  The size-class base **is already sweepable** —
`bfbench.c:421,878,1206` (`--min-record`), `runner.py:372-373`, and `configs/b1.json` is the
focused experiment.  One thing blocks the reference's own default.

- [ ] `src/bf_config.c:564` does `if( n < 8 ) n = 8;`.  The reference's default is **4**
      (`config.rs:27`), ours is 64, and §2.7 shows the relation is not monotonic — so the gap
      between them cannot be reasoned across, only measured, and today it cannot be measured
- [ ] verify the derived ladder is sane at base 4 (class count, the 4096 B ceiling,
      de-duplication of equal classes) before adding the axis
- [ ] add `bf_min_record` as an H3 axis including 4 and 64
- [ ] fix `src/bf_config.c:78-79`, which still carries the **retracted** claim that the
      reference's benchmark sets `cb_min_record_size` per workload.  It does not; nothing in
      `benchmark/` or `dev/` overrides the default.  The corrected version is already at
      `bf_config.c:51`

### H1b — forward `bf_copy_on_access` through the harness
Copy-on-access is the half that is genuinely unwired: `copy_on_access` appears **nowhere** in
`bfbench.c` or `runner.py`, so the mechanism landed in `c99c040` has never been swept and §2.4's
retention gap has no remedy measurement.

- [x] `--copy-on-access` in `bfbench.c`, forwarded from `runner.py`, echoed in the result
      JSON (`309ea3f`); liveness-checked: 0/10/40/100 move relocations, shed and evictions
- [x] axes taken from `benchmark/bench_bftree.toml` — `configs/h1b.json`, as two 1-D sweeps
      through the defaults (the cross product is >1 day at the steady-state warmup)
- [x] upgrade-shed as a SUT: `bf_shed` (`build_suts.sh --all`), crossed with the coa axis
- [x] ordering: **no constraint** — `bf_copy_on_access` is a global the ring re-reads on
      every (re)initialisation (`bf_circular_buffer.c:328`), so it survives a later
      `bf_cache_size`/`bf_min_record` rebuild; §3.4's claim that it is per-cache was wrong
- [x] run `configs/h1b.json` (54 runs, 169.6 min, 0 failed, clean `309ea3f`) and the per-seek
      confirmation `configs/h1b_seek.json` (clean `f08e09b`).  **DONE 2026-09-24; result below.**

**Result (v100, 4M rows, 32 MiB budget, zipf 0.9, 120 s warmup; every cell saturated,
evictions > 0).**  Hit rate is PER SEEK (`seek_served`/`seek_leaf`, `e153ea9`):

| copy_on_access | hit % / read | cached_records | evictions | model hit % |
|---|---|---|---|---|
| 0   | 46.8 | 87k | 93k–201k | 45.4 |
| 10  | 48.6 | 82k | 236k–241k | 47.9 |
| 20  | 48.9 | 77k | 259k–272k | 48.8 |
| 40  | 48.8 | 68k | 300k–347k | 49.6 |
| 100 | 40.2 | 24k | 1.1M–1.2M | 42.5 |

- "Model" = a record-level simulation of the same policy (FIFO ring, admission p=0.3 on miss,
  copy-on-access with the old slot left as dead space until the head passes, 88k slots).  The
  engine tracks it within ~1.5 points: **the implementation reaches its policy's ceiling.**
  The prediction in `h1b.json` holds — an interior optimum (20–40), and strict relocation
  (100) churns the ring into dead space (live `mini_page_bytes` 16.0 MB → 4.9 MB).
- **Throughput: no gain.**  h1b (within-campaign): stock 26,995 ops/s; bf 0.92–0.95x stock at
  coa 0–60 with coa=0 nominally best; 0.58x/0.75x at 80/100 (spreads up to 29%).  `bf_shed`
  is never better than `bf`.  Promotion axis: hit flat for promotion ≥ 5; promotion = 1 never
  saturated (0 evictions).  h1b_seek ran ~35k ops/s for the same cells: cross-campaign numbers
  are not comparable (powersave governor), as §6.5 says.
- **Metric correction (the bigger finding).**  `mini_page_hits/(hits+misses)` counts LOOKUPS:
  one point read makes several (descent shortcut, `RecordExists` at the leaf and in
  `fetchPayload`, each counted again by its `bf_btree.c` wrapper), so a miss counts ~1.8x and a
  hit ~1x.  Every record hit rate quoted before 2026-09-24 is 10–15 points low (h1b coa=0:
  32.7% by lookups, 46.8% per read) — including §2.4's "18–25 points below the Zipf ideal".
  `report.py` now uses the seek counters and suffixes old lookup ratios `L`.
- Also fixed: `bfbench.c` kept at most 40 `bf_cache_stats` rows while the pragma emits 43+,
  silently dropping `wal_commits` and `group_*` from every result JSON.
- **Verdict:** retention policy is not what holds reads back on this box.  Leave
  `bf_copy_on_access` at 10 (within noise of the optimum, matches the reference default).

### D3-core — let a buffered record shadow a same-key base cell
*From: perf plan Stage 3(c), and the precondition D3a and D3b both need.*  Gated behind V0 and
M1.

`src/btree.c:10593-10598` states today's invariant outright: *"Updates (loc==0) fall through to
the base write — this keeps a mini-page INSERT for a key that also exists in the base leaf
impossible, simplifying the merge rules."*  That single simplification is what blocks **both**
D3a and D3b, for different reasons, so it is lifted once rather than twice.

The reference has no such invariant: its insert is an **upsert** and a dirty INSERT simply wins
over the base record (`mini_page_op.rs:474`; see §4.4).

**DONE 2026-09-29.**  Most of it already existed: write-back delete (Stage 2.3) creates the
shadow state (delete then re-insert of a base row), so the forward/reverse merge picks
(`bfMergePick`: `insKey==baseKey` drops the base cell), `Count` (merged), the flush
(`bfApplyOneRecord` → `sqlite3BtreeInsert` overwrites) and replay were already upserts.  The
one hole was the **point seek**: its exact-match exit returned the BASE cell, so a write cursor
(UPDATE's `OP_Column` reads of the old row, and the index maintenance built from them) or any
seek on a single-leaf table (no descent ⇒ no shortcut) read the stale value.

- [x] exact-match exit asks `sqlite3BfBtreeKeyDirtyOp` and parks on a shadowing `BFOP_INSERT`
      (`btreeBfParkOnMini`, factored out of the not-found exit); counter `shadow_serves`
- [x] `bench/gen_update_stress.py` (6th generator in difftest/`stress_buf.sh`): checkpoints a
      populated base, then updates it — point/range/reverse/count reads, single-leaf table,
      overflow values, indexed column changes, index-driven multi-row UPDATE, delete/re-insert,
      REPLACE, rowid change, ROLLBACK, savepoints, mid-session checkpoints.  ~800
      `buffered_updates` and ~150 `shadow_serves` per script
- [x] **mutation test:** with the shadow serve compiled out, 109/162 difftest cases diverge
      (the new generator, `gen_stress` and `gen_rollback_stress`) — the oracle sees it
- [x] no ablation switch: it is correctness, needed with D3a off too (re-insert after delete)
- [x] full gate 50/50 (all four difftest variants incl. the cycling ring); SIGKILL after 400
      committed update transactions over a checkpointed base recovers byte-identical to stock
      under read-first and checkpoint-first, and stock reads the checkpointed file identically

Risk: high, and concentrated here rather than in the two items below.  Cursor invariants
(`BTCF_BfLeaf`, `BTCF_ValidNKey` — the Phase 1 scan bug lived here), splits, and the merge path,
which still needs the base page.

### D3a — ordinary existing-row UPDATE buffering
*From: handoff P4.*  Needs D3-core.  Win: WAL volume — updates emit `rec frames/commit = 0`
today and take the page-image path.

`src/btree.c:10577-10585`: when `loc==0` and the key length matches, the overwrite returns
through `btreeOverwriteCell()` **before** the BF block is reached.  Nothing about avoiding the
descent's leaf read changes that; this is a separate route into the buffer.

**DONE 2026-09-29 (correctness-gated; not yet measured by a campaign).**
- [x] representation: a `BFOP_INSERT` upsert — no new op, no payload version change; every
      consumer (log, replay, rehydrate, flush, checkpoint) already treats INSERT as upsert, and
      a mini-page overwrite clears the record's LOGGED bit so the new value is re-logged
- [x] route: the existing write-back-UPDATE block (rows living only in the mini-page, Phase 2)
      widened to a cursor on a base cell (`sqlite3BfBtreeUpdateCell`); behind
      `SQLITE_BF_NO_UPDATE_BUFFER`; counters `buffered_updates`, `update_fallbacks`
- [x] scope kept: SAVEPOSITION / preformat / nZero / value > `BF_MAX_MINI_PAGE` fall back to
      the base write (for a mini-page row: flush + re-seek first, as before); secondary indexes
      stay write-through
- [x] tripwire (NOT QUOTABLE; 1,000 single-row updates of a checkpointed 20k-row table):
      commits emit **1 record frame, 0 page frames** (stock: 1 page frame), so at group 1 the
      bytes per commit equal stock's (frames are fixed-size) and at group 32 the WAL holds
      ~1/28 of stock's frames before checkpoint.  The checkpoint then writes one page image per
      distinct dirty leaf (335 for those 1,000 updates).  `NO_UPDATE_BUFFER`: 531 page frames
      in a 500-update script vs 31 with buffering
- [x] differential (all variants), rollback, savepoint, recovery, checkpoint: see D3-core
- [ ] **measure** at the D gate: H6 (insert, ordinary update, mixed) with the switch as an axis

### D3b — blind INSERT: drop the uniqueness-probe leaf read
*From: perf plan Stage 3(a)(b)(d).*  The general path needs D3-core; the safe subsets named below
can be measured first without it.  Win: read I/O, not WAL volume — profile it separately and do
not let it claim D3a's result.

**Evidence, 2026-09-08:** every buffered insert faults in a 4 KiB base page — on btrfs, BF read
3.9 KiB/op against stock's ~100 B/op while writing 24x fewer bytes and running 31x slower
(2,028 vs 62,566 ops/s).  This is the largest expected win on real storage.

`sqlite3BtreeInsert` needs `loc`, `loc` comes from the descent, and *that descent is what reads
the leaf*.

**BUILT 2026-09-30 (correctness-gated; measurement is the D campaign).**  Design as landed:

- **Where the read is.**  Every explicit-key INSERT runs `OP_NotExists` first, and *that* seek
  reads the leaf.  For a plain INSERT its answer is required (a duplicate must fail).  For
  `INSERT OR REPLACE` on a rowid table with no index, trigger or FK, both of its exits are the
  next instruction, so the answer is irrelevant -- the reference's upsert.  `vdbe.c` detects
  exactly that shape (`p2 == pc+1`) and arms the cursor instead of seeking
  (`sqlite3BtreeBfArmBlind`); `sqlite3BtreeInsert` then descends only to the leaf's PARENT
  and buffers a `BFOP_INSERT` upsert against the child (D3-core makes that correct whether or
  not the key exists).  Anything declined seeks for real and continues as before.
- **Knowing the child is a leaf** without reading it: SQLite interior pages do not record
  height, so `BfCache.aLeafBit` is a bitmap of pages known to be non-root table leaves -- set
  when a descent enters one (`moveToChild`), cleared on free (`ForgetPage`), allocation,
  `xTruncate` and every rollback.  Roots are never recorded (`balance_deeper` changes a root's
  level in place).  A plain INSERT is never blind; neither the safe-subset idea (APPEND /
  PHANTOM) nor a full-page gap cache was needed.
- Switch `SQLITE_BF_NO_BLIND_INSERT`; counters `blind_inserts`, `blind_no_leaf`,
  `blind_refused`.  Known limitation: a ROLLBACK clears the whole bitmap (conservative), so a
  rollback-heavy workload goes blind rarely (crash test: 229 blind of ~2.5k REPLACEs at 10%
  rollbacks).  Tracking the pages a transaction allocated would make that exact.
- `bench/gen_blind_stress.py` (7th generator): page reuse (DROP/CREATE), `DELETE FROM`,
  VACUUM, splits under ROLLBACK/savepoints, root-leaf growth, auto-rowid after large blind
  keys, and **512/1024-byte pages** -- a stale bit is only observable at depth >= 3, and with 4
  KiB pages the generator could not see a bitmap that was never cleared (216/216 with every
  clear compiled out).  With small pages that mutant fails 108/216.
- Validation: full gate 50/50; SIGKILL after 500 committed REPLACE/DELETE/UPDATE transactions
  on a 512-byte-page tree recovers byte-identical to stock in both recovery orders.

**Seven older bugs this generator found (all reproduced with D3b compiled out, all fixed):**

| # | bug | symptom | fix |
|---|---|---|---|
| 1 | a root that was a leaf became interior in place (`balance_deeper`) keeping its mini-page | a deleted row served by a point read after the table shrank back | forget the root's mini-page there |
| 2 | `DELETE FROM t` zeroes the root in place | deleted rows served | forget the root after `clearDatabasePage` |
| 3 | `sqlite3BtreeTransferRow` bounds-checked a BF-served payload against the page | **every VACUUM (and xfer `INSERT…SELECT`) of a table with buffered rows: "malformed"** | skip the page bound for `bfOnMini`/`BTCF_BfLeaf` sources |
| 4 | VACUUM renumbers pages; the cache and the log kept old pgnos, and `CopyFile` commits via the pager, skipping the CLEAR hook | an extra row until reopen; after reopen 17 rows dumped twice | flush + stage CLEARs as VACUUM opens main's txn, clear the cache after the copy |
| 5 | ring: the head sweep reclaimed a FREELISTED block without unlinking it; once re-freed, two chains shared a node | segfault in `bfFreeListRemove` (cycling ring) | drop that size class's chain when the sweep reclaims a member |
| 6 | a dirty record larger than one WAL frame (small pages) cannot be logged | INSERT of a ~1.8 KB row at 512 B pages: "malformed" at commit | `bfDirtyRecordFits`: such records write through |
| 7 | `bfScanCanMerge` read `curIntKey` before the first descent -- it is UNINITIALISED | a merge scan armed on an INDEX cursor: covering-index `count(*)` "malformed" | test `pKeyInfo` only (also fixed in the new arm check) |

### M2 — full-page / gap cache (`BF_LOC_FULL`)
*From: parity plan B3 (corrected 2026-09-21), handoff P5.*  Currently **zero lines of logic**.
Its evaluation needs H2's trustworthy paper-shape arms: under scrambled zipf a full-page
promotion admits ~34 records to serve 1 and is ring waste; under contiguous zipf it can be a
large win.

Three corrections that change the design, all verified against `../bf-tree`:

1. **There is no 2 KiB rule.**  `DEFAULT_MAX_MINI_PAGE_SIZE = 2048` (`config.rs:24`) is marked
   `// Deprecated`.  The real bound is derived: `leaf_page_size - max_record_size_with_meta`,
   cache-line aligned down (`tree.rs:194-210`).
2. **On the read path it is an ALTERNATIVE to record caching, not an addition.**  `tree.rs:1419`:
   after the promotion dice, `if config.read_record_cache` insert `OpType::Cache`, **else**
   `upgrade_to_full_page`.  Turning it on turns record promotion off.
3. **On the write path it is a consequence of merging, not of a threshold.**  When a mini-page
   cannot grow it merges into base and is deallocated; *then*, if `write_load_full_page`
   (default true, `config.rs:155`) and the base page is non-empty, a full page is created
   (`mini_page_op.rs:938-956`).

The reference calls it a **gap cache, not a record cache** — "it caches the entire gap"
(`mini_page_op.rs:936`).

**2026-09-30 — measure first (owner decision).**  In this fork a full-page mirror in the ring
would duplicate SQLite's own page cache, which already holds whole leaves and answers absent
keys without I/O, and which the harness already gives part of BF's budget.  What Bf-Tree's
full page really buys is ONE pool in which pages and records compete.  So the question is
asked with existing knobs first: `configs/m2_split.json` moves a fixed 36 MiB between the
ring (2..32 MiB, new runner key `ring_bytes`) and the page cache, on scrambled and contiguous
zipf point reads and on contiguous range scans.  Page caching winning per byte on `zipfraw`
=> build M2 as a unified pool; a wash => document it as a non-transfer.
- [ ] run `configs/m2_split.json` and decide.  **First run INVALID** (`results/m2_split`):
      its `zipfraw` arm silently ran scrambled zipf (bfbench spelled it `zipf-raw` and fell
      back on unknown names -- fixed `d1f6884`, it now dies).  That accident made it a
      replication, and the replication failed: bf at a 16/32 MiB ring ran 33.6k/38.0k ops/s
      in one window and 21.8k/24.7k in another, same bytes/op, less CPU (I/O wait).  So the
      first run's apparent 1.15x at a 32 MiB ring is NOT evidence.  Rerun with the new
      `runner.py --shuffle 7` into `results/m2_split_v2`.
- [x] **Rerun `results/m2_split_v2` (shuffled, 36/36, dists verified in the result JSON):**

  | workload | stock ops/s | bf at ring 2/4/8/16/32 MiB (x stock) | read B/op stock vs bf |
  |---|---|---|---|
  | point, scrambled zipf | 34.1k | 0.85 / 0.85 / 0.96 / 0.93 / **1.14** | 1633 vs 1363 at 32M |
  | point, contiguous zipf-raw | 70.6k | 0.88 / 0.87 / 0.86 / 0.79 / 0.88 | 605 vs 610-616 at EVERY split |
  | 32-row scan, zipf-raw | 18.6k | 0.80-0.81 at every split | 1718 vs 1679-1718 |

  (32M cell spread 0-1%; the 2M/4M/16M scrambled cells 14-21%.  Seek hit 31-56% by ring size;
  cached_records 10k-175k; evictions > 0 everywhere.)
- **Decision input for M2:**
  1. Scrambled zipf: record granularity beats page granularity per byte -- the more of the
     budget the ring gets, the better; 32 MiB ring + 4 MiB pcache is +14% over stock with 17%
     fewer bytes read.
  2. Contiguous zipf: BF reads the SAME bytes per op as stock at every split -- the hot
     leaves already sit in the page cache, so the ring caches records whose pages are cached.
     BF's 12-21% loss there is CPU on the BF read path, not I/O.  A full-page mirror in the
     ring cannot save I/O that is already not being spent, so the reference's M2 cannot close
     this gap.  **M2 as designed = non-transfer**; the gap is a read-path overhead to profile.
  3. The harness default split (16 MiB ring + 20 MiB pcache at this budget) is dominated by
     the ring-heavy 32 + 4 split on all three workloads.
      Clean from the first run (scan arm, drift-free by construction? no -- but consistent
      across all five rings): range scans are 0.83-0.86x of stock at EVERY split, because
      the record cache never serves a scan and BF pays merge/flush overhead on top.
- [x] **M2a (write side):** mirror the leaf after a mini-page merges to base.  Built 2026-12-22
      (log); `SQLITE_BF_NO_WRITE_FULL_PAGE`.
- [ ] **M2b (read side):** full-page promotion *instead of* record promotion.  A **mode** — the
      campaign treats it as a third arm, not a flag stacked on the others.
- [ ] copy-on-access and eviction for full pages
- [ ] report raw and scrambled zipf separately

**2026-10-03 -- M2 BUILT (reopened by H7's `results/dio`), correctness-gated, NOT measured.**
The reference's read-side trigger, in the same ring as records, served at the pager:
- *Trigger* (`mini_page_op.rs:932-956`, reached by read promotion, `tree.rs:1419`): a CLEAN
  mini-page whose next size class would be >= page size (or no class fits) gets a
  `BFOP_CACHE`/`PHANTOM` write answered `BF_WANT_FULL`; `sqlite3BfBtreePromoteRecord` then copies
  the leaf (`pCur->pPage->aData`, refused if the page is WRITEABLE/DIRTY) into one slab
  (`BfMiniPage` header, flag `BF_MINI_F_FULL`, + page bytes; map `BF_LOC_FULL`).  Scattered keys
  stay records, clustered leaves become pages -- adaptive by construction, one FIFO /
  second-chance pool (`bfFullCopyOnAccess`; `evictCallback` unlinks full pages).
- *Served at the pager:* `readDbPage` asks `sqlite3BfFullPageRead` first (memcpy, no WAL/db read).
- *Coherence -- every drop point, and how each is tested:*

  | drop | why | caught by |
  |---|---|---|
  | `pager_write` (first write of the page) | page about to differ | `gen_fullpage_stress`: mutant fails 29-32/54 per variant |
  | `bfCacheTruncate` -> `FullPageDropFrom` | shrink, or pager reset after ANOTHER connection wrote | `bench/fullpage_reset_repro.sh` (two pagers, one file): mutant serves 51/301 changed rows |
  | `ForgetPage` | page freed | redundant in one connection (reuse goes through `pager_write`); kept defensively |
  | `sqlite3PagerMovepage` (both pgnos) | renumbering | unreachable: only caller is auto-vacuum `relocatePage`, and BF is off on auto-vacuum DBs (`btreeUsesBfCache`) |
  | `ClearCache`, `RecordWrite` (INSERT/DELETE on a FULL entry) | rollback; buffered mutation needs a mini-page | covered by the suites |

  Full slabs never go on the free list (size is not a class); an unlinked one is an orphan the
  sweep reclaims.  `nodeSize` is u16, so 64 KiB pages never make full pages.
- Ablation `SQLITE_BF_NO_FULL_PAGE`; SUT `bf_nofull` (`build_suts.sh --all`).  Counters
  `full_page_creates / reads / drops / evictions` in `bf_cache_stats`.
- `bench/gen_fullpage_stress.py` (in difftest `BUF_GENS` and `stress_buf.sh`): hot-leaf
  promotion under a tiny pcache, then every way a leaf changes -- txn / rollback / savepoint,
  splits, page reuse via DROP+CREATE, VACUUM, checkpoints -- at 1 KiB and 4 KiB pages.
- [x] **Campaign** (the M2 letter gate): dio-style, direct_io true/false; bf vs bf_nofull vs
      stock; rings 4/16/32 MiB; zipf + zipf-raw point arms and the scan arm; warmup in ops;
      shuffled.  Question: does it recover H7's clustered-read and scan reversal without
      costing scrambled reads?
- **`results/m2` (2026-10-05, `e61864f`, 84/84, 209 min, `--shuffle 7`, every direct run proven).**
  **Throughput is NOT quotable from this campaign:** device wait per direct read stepped from
  ~72 us (runs 0-38) to ~135 us (runs 39-83) and CPU/op drifted with it (powersave laptop);
  bf and bf_nofull are behaviourally identical on scrambled zipf (0 full pages, same hit rate,
  same reads) yet differ up to 1.7x in ops/s.  What IS quotable: **device reads per op under
  direct I/O**, identical across repeats to 3 decimals (pcache misses minus full-page reads):

  | arm (direct) | stock | ring 4M bf / nofull | ring 16M bf / nofull | ring 32M bf / nofull | full-page reads/op at 32M |
  |---|---|---|---|---|---|
  | point, scrambled zipf | 0.644 | 0.577 / 0.577 | 0.489 / 0.489 | 0.442 / 0.442 | 0 (no full pages made) |
  | point, contiguous zipf | 0.375 | 0.389 / 0.389 | 0.409 / 0.421 | **0.453 / 0.478** | 0.178 |
  | 32-row scan, contiguous | 0.698 | 0.724 / 0.724 | 0.804 / 0.830 | **0.943 / 1.232** | 0.289 |

  1. **Scrambled reads: no cost**, by construction -- no leaf ever reaches the trigger.
     BF still reads 1.46x fewer device pages than stock at 32M (H7's win, replicated in bytes).
  2. **Scans: M2 recovers most of what the ring took** at 32M (-23% device reads vs nofull),
     but BF is still 1.35x stock.  The rest is scan promotion itself -- M3.
  3. **Clustered point reads: a small recovery** (-5% at 32M, -3% at 16M); BF stays 1.21x
     stock at 32M.  Full pages replace the hot records instead of adding to them: record
     hit 54% -> 4% and cached_records 175k -> 126k, so the leaf now comes back through the pager
     (pcache miss -> memcpy) instead of the descent shortcut.  At 4M the ring churns full pages
     before any reuse (1094 creates, 0 reads), a pure displacement with no device effect
     because the 32 MiB pcache holds those leaves anyway.
  4. **Verdict:** M2 is a partial recovery, not a closing of H7's reversal: the remaining gap is
     a fixed pcache too small to hold the hot leaves (4 MiB at 32+4) plus scan promotion.
     A throughput figure needs a re-run on a quiet, `performance`-governor machine (owner).

### P1 — the point-read CPU path (M2's residual gap) — **profiled 2026-10-01; 3 accidents fixed, 1 correctness bug**
*Named "H2" in commits `86229da` and `5a04bdb` and in two §9 entries of 2026-10-01; renamed P1
the same day because H2 is already the paper-shape warmup milestone below.*
*From: M2's finding 2.*  perf on zipf-raw point reads, 32 MiB ring + 4 MiB pcache vs stock at
36 MiB pcache (frame-pointer builds of the campaign amalgamation; 100 s warmup, 40 s sampled
under the campaign cgroup).  BF spent 17-22% of samples in libc (stock 5%).  What the data named:

| frame | share of BF samples | verdict |
|---|---|---|
| `memset` of the whole 4 KiB recycled page in `bfCacheFetch` | 7% E-cores, 0.9% P-cores | **accident**: pcache content is undefined on fetch; pcache1 never zeroes.  Removed. |
| libc `memcmp` per binary-search step (`bfKeyCompare`) | 4% | **accident** for 8-byte rowid keys.  Inline big-endian u64 compare. |
| 4 KiB cursor scratch `realloc`+`free` per statement | 2% | **accident**: one spare kept in `BfCache`.  `sqlite3BfBtreeScratchGet/Put`. |
| `btreeBfServeFromCache` (map lookup + mini-page search at the leaf edge) | ~19% incl. | the shortcut's probe; paid on every seek, hit or miss |
| leaf-exit `KeyTombstoned` + `fetchPayload` `RecordExists` + promotion | ~7% incl. | re-probes the mini-page the shortcut just missed in |
| +27% pcache misses (0.48 vs 0.375 per op) -> more `pread`s from the OS cache | sys time | the split: 4 MiB pcache; block-layer bytes are equal |

- [x] the three accidents; quick + full gate green
- [x] A/B, within one session, ABBA order, 40 s after 100 s warmup, campaign cgroup (**smoke
      grade, not quotable**): stock 47.4k ops/s (2 runs), pre-fix 41.8k (3 runs, 0.88x), fixed
      43.8k (3 runs, 0.925x).  Every fixed run beat every pre-fix run.  The letter campaign
      must re-measure it.
- [x] **Correctness bug found reading the compare code: rowid keys sorted negatives AFTER
      positives.**  `bfEncodeRowid` wrote plain big-endian two's complement, and a second
      encoder in `sqlite3BtreeInsert` did the same.  With buffered rows a table returned
      `ORDER BY id` as `-10,1,2,3,5,-4,-1`, `WHERE id<0` missed buffered negatives, and an
      auto-rowid after a buffered max returned the wrong `max(id)`.  Fixed by flipping the
      sign bit in the one encoder (`sqlite3BfEncodeRowid`) and one decoder (`bfDecodeRowid`,
      replacing five inline loops).  The bytes are logged verbatim: **WAL payload v4**.
      `gen_merge_stress.py` now straddles zero in ~1/3 of seeds (its own RNG, so old seeds
      emit the same script); the unfixed HEAD fails 36/216 of its runs, the fix passes.
- [ ] parity gap, not fixed: the reference's 2-byte `preview` is taken AFTER the leaf's common
      key prefix (`leaf_node.rs:96`, prefix from the fences).  Ours takes the first two bytes
      of an 8-byte big-endian rowid -- constant for every row in a leaf, so the preview never
      decides a comparison and every search step dereferences the key bytes.  Needs a
      per-mini-page prefix (fences) to port faithfully.
- [x] redundant probes -- built and committed 2026-10-01 (owner: keep it): the probe memo
      (`BtCursor.bfAbsentLeaf/Key/Gen`, `BfCache.nInsertGen`, counter `probe_memo`, switch
      `SQLITE_BF_NO_PROBE_MEMO`).  After a shortcut miss that found NO record for K in leaf L,
      the leaf exit skips `KeyTombstoned`/`KeyDirtyOp` and `fetchPayload` skips `RecordExists`,
      while no `sqlite3BfRecordWrite` (the only path that adds a key) has run.  Fires on every
      leaf seek (`probe_memo`/op = `seek_leaf`/op = 0.454).  Gate green.  **Buys nothing
      measurable**: smoke ABBA (not quotable) stock 48.4k, without 45.6k, with 45.8k (+0.4%,
      inside run spread) -- the re-probes hit lines the shortcut had just pulled into cache.
      The generation guard is oracle-blind: a mutant without it passes difftest 720/720 (the
      stale case needs a same-row write between one cursor's seek and its column read, inside
      one statement).  I recommended dropping it (no gain, an untestable invariant); the owner
      chose to keep it.  It ships with its switch, so the letter campaign can still attribute it.
- [x] re-profile (2026-10-01, memo build): libc is down to stock's level.  The shortcut is
      19-23% inclusive, and **60% of `bfBinarySearch` is one load: the record's key bytes**
      (`mov (%rsi),%rdx`), a cache miss per search step; 8% more is the preview byte.  That is
      the cost the preview exists to avoid, so the preview-prefix port above is next, now on
      evidence.

### H7 — direct-I/O measurement VFS — **DONE 2026-10-01: built, campaign run (`results/dio`)**
*Why now.*  Every read result so far shows BF avoiding bytes (17-29% fewer block reads) and
converting almost none of it into throughput, because under buffered I/O an avoided miss is
usually an OS page-cache hit (§2.4, §7.1).  P1's profile confirms it from the other side: at
contiguous zipf the extra page-cache misses BF does take are `pread`s served from the OS cache,
syscall cost only.  `../bf-tree` measures with direct I/O precisely so a miss costs a device
read.  Until we can do the same, "BF saves I/O" cannot be priced.

This does **not** reverse §7.1: SQLite core and its unix VFS stay untouched, and stock remains
the comparison.  The VFS is harness-side, both SUTs use it, and it is reported as a second
I/O mode beside buffered, never instead of it.

- [x] `bfbench --direct-io`: register a shim VFS over `unix` (`sqlite3_vfs_register`, not
      default for anything else) that opens **the main database only** with `O_DIRECT`.  Bounce
      buffers aligned to the logical block size for every read/write, since pcache buffers are
      not 4 KiB-aligned and the 100-byte header read is neither aligned nor block-sized.  WAL,
      shm and journals stay buffered (unaligned WAL frame offsets; the read campaigns write
      nothing).  `mmap_size=0` asserted.
- [x] verify the filesystem honours it: the work dir is btrfs (zstd mount, `nodatacow` on the
      dir) over LUKS -- btrfs falls back to buffered I/O for compressed extents.  Proof per run,
      not assumed: `/proc/self/io` `read_bytes` ≈ pcache misses x page size, and the data file's
      resident page-cache pages (`fincore`/`mincore`) do not grow during the measured window.
      If btrfs will not cooperate, use a dedicated ext4/xfs loop image or partition and record
      it in the manifest.
- [x] correctness: the shim must be invisible.  `bfbench verify`-style full read (count +
      checksum of every row) identical across buffered/direct for stock and bf, plus the
      integrity check; a short read/write mixed run under direct I/O for both SUTs.
- [x] `runner.py` key `direct_io` (default false) forwarded to every SUT; manifest records the
      mode, fs type and alignment; `report.py` labels direct-I/O cells.
- [x] **built 2026-10-01.**  Shim: every file goes through `dioMethods`; for the main db a
      second `O_DIRECT` fd serves `xRead` and aligned `xWrite` (bounce buffer, 4 KiB
      alignment), everything else forwards; `xFetch` returns no mapping; EINVAL dies.  Work
      dir (btrfs, `C` attr = nodatacow, so no compression) honours it: a direct stock run kept
      the db at 4 resident pages throughout with block bytes/op == pcache misses x 4096
      exactly (2632 = 2632); buffered grew 20k -> 74k resident pages.  Correctness: one
      seeded mixed run (read/update/insert/scan/negative-read, 60k ops, ops_per_txn 4) for
      stock and bf, buffered and direct -- all four integrity `ok`, 0 read errors, and the
      SAME `.sha3sum` (`2672769a...`); 53k/47k direct writes, 0 unaligned fallbacks.  Runner
      forwards `direct_io` and warns/excludes on residency growth >256 pages; report shows an
      `I/O mode` row.  `dio_smoke` 8/8, every direct run proven (4 -> 4 pages).
- [ ] `configs/dio_smoke.json` (tripwire, not quotable), then `configs/dio.json`: the m2_split
      arms (scrambled + contiguous point reads, scans) at the 32 MiB ring split and the
      default, buffered vs direct inside ONE campaign, shuffled.  The cgroup cap stays, but
      under direct I/O it no longer decides the result.
      `configs/dio.json` is written: 48 runs, rings 4/16/32 MiB x {buffered, direct},
      warmup 2M ops (300k for scans), 2 repeats -- it re-asks M2's split question where a
      miss is a device read.  Smoke signal, NOT quotable (200k-op warmup): under direct I/O
      on contiguous zipf, BF at 32+4 read MORE block bytes than stock (2441 vs 1534 B/op) --
      the 4 MiB pcache cannot hold hot leaves stock's 36 MiB does; on scrambled zipf it read
      13% less.
- [x] **`results/dio` (2026-10-01, 48/48 runs, 108 min, shuffled, clean `ea90ee3`; every direct
      run proven -- db resident pages 4 -> 4 in all 24; buffered runs held ~73.8k of the db's
      111k pages in the OS cache).**  Medians of 2, bf/stock ops/s, block bytes/op stock/bf:

      | arm | mode | stock ops/s | ring 4M (+32 pc) | ring 16M (+20) | ring 32M (+4) |
      |---|---|---|---|---|---|
      | point, scrambled zipf | buffered | 33.6k | 0.88x, 0.96x B | 0.98x, 1.04x B | 1.12x, 1.21x B |
      | point, scrambled zipf | **direct** | 14.1k | **1.09x, 1.12x B** | **1.26x, 1.32x B** | **1.49x, 1.45x B** |
      | point, contiguous zipf | buffered | 67.8k | 0.91x, 0.98x B | 0.95x, 0.99x B | 0.90x, 1.01x B |
      | point, contiguous zipf | **direct** | 23.5k | 1.02x, 0.96x B | 0.82x, 0.89x B | **0.79x, 0.78x B** |
      | 32-row scan, contiguous | buffered | 17.9k | 0.84x | 0.85x | 0.82x |
      | 32-row scan, contiguous | **direct** | 9.2k | 0.85x, 0.96x B | 0.79x, 0.84x B | **0.60x, 0.57x B** |

      Seek hit / cached_records / evictions (direct, measured phase): 36.4% / 21k / 179k at 4M,
      48.6% / 82k / 129k at 16M, 56.5% / 159k / 92k at 32M (scrambled; buffered within 0.1 pt).
      Spreads: most cells <=15%; the bf 32M scrambled direct cell is 1.3%, its stock 14.9%.
      Powersave governor throughout.

      **What it says.**
      1. **The point-read win is real once a miss is a device read.**  Scrambled zipf: 1.49x
         at a 32 MiB ring, against 1.12x buffered from the same bytes saved.  This is the
         first within-campaign measurement where BF's avoided I/O converts into throughput at
         the paper's order of magnitude -- outcome 2 of §6, quantified.
      2. **Clustered access reverses the split.**  Contiguous zipf under direct I/O: every MiB
         moved from pcache to ring costs MORE disk reads (0.96x -> 0.78x B/op) and throughput
         (1.02x -> 0.79x).  A 4 KiB page holds ~36 hot rows; the ring spends ~178 B per
         record.  Pages win per byte when hot keys share leaves.  **This reopens M2**: its
         "non-transfer" verdict was measured under buffered I/O, where the page arm was
         nearly free.  With real misses the reference's answer -- one pool that holds full
         pages for hot leaves and records for scattered keys -- has a measured case.
      3. **Scans pay twice.**  The ring never serves a scan, yet scans promote: evictions 182k-
         442k with 0% seek hits, while the pcache shrinks.  At 32+4, 0.60x and 1.77x the disk
         bytes of stock.  M3 (separate, lower scan promotion rate, as the reference has) is
         now a measured problem, not a parity checkbox.
      4. No single fixed split wins: 32+4 for scattered keys, page-heavy for clustered/scans.
- [ ] read the outcome against §6's three outcomes: a win that appears only under direct I/O
      is outcome 2 quantified -- the thesis's central measurement claim.

### D4 — the 64 B write-amplification question, still open
*From: perf plan Stage 4.*  `pg frames/commit` regressed 1.00 → 3.74 at 64 B payloads (write
volume 182 → 924 MiB) when the derived size classes landed.  Two candidate causes were never
separated: larger mini-pages evict sooner (fewer fit in the ring), versus each eviction
merging into a base page that then goes to the WAL as a page image.

**Nobody has re-measured it** since the size classes became honest (`31d2a33`) and
`MiniPageCopy` stopped re-logging already-logged records.  It may be fixed.

- [ ] instrument merges and evictions per insert at 64 B; compare pre- and post-fix builds
- [ ] if it survives, the reference's answer is M2a — merge, then mirror the leaf as a full
      page — so fix it there rather than inventing a per-insert fallback

### M3 — separate scan promotion rate
*From: parity plan B4, handoff P6.*  `scan_promotion_rate` is distinct from
`read_promotion_rate` in the reference (`config.rs:38`).  One knob for both means scans either
thrash the ring or point reads under-admit.

- [x] `PRAGMA bf_scan_promotion` -- **built 2026-10-05, `89ccce2`, gate GREEN 51/51.**
  The reference's scans promote PAGES only (`range_scan.rs:406/461/493`, each behind
  `should_promote_scan_page`, `tree.rs:466`; default 30 = its read rate, `config.rs:23,130`).
  Ours used to treat every row a scan read as a read-promotion candidate.  Now:
  - *Scan rows:* `BtCursor.bfScan` is set by `TableMovetoForScan` (wrapper), `First`, `Last`, and
    cleared by a point `TableMoveto` (kept across `btreeMoveto`'s restore re-seek).  In
    `sqlite3BfBtreePromoteRecord` a scan row goes to `bfScanPromoteLeaf` and promotes no record.
  - *Per leaf:* the first row a scan reads on a leaf (`bfScanLeaf`) rolls `bf_scan_promotion`
    once; on success the clean leaf (same WRITEABLE/DIRTY rule as M2) becomes a full page.
    A leaf with buffered records is skipped (the reference merges first; a read txn cannot).
  - Counters `scan_leaves`, `scan_promotions`; config echo `scan_promotion_rate`.  Ablation
    `SQLITE_BF_NO_SCAN_PROMOTION` (SUT `bf_noscan`); harness `--scan-promotion` /
    runner key `scan_promotion`.
  - Oracle: `promo100` variants (difftest + crash) also set `bf_scan_promotion=100`;
    `gen_fullpage_stress` reaches it heavily (1742 scan promotions, 7289 full-page reads at
    seed 3).  Mutant without the clean-page check: 36/360 divergences.
  - Smoke (NOT quotable, direct, 32M): scans 0.841 device reads/op bf vs 0.940 noscan vs
    0.697 stock; mixed 90/10 scrambled: scan full pages displace point-read records (cached
    146k -> 24k, seek hit 27% -> 12%) at ~equal device reads.
- [x] campaign `configs/m3.json` -> `results/m3` (64 runs): scan_zipfraw + mix_zipf, bf vs
      bf_noscan vs stock, rings 4/16/32, buffered/direct, + scan_promotion 0/100 sweep.
- **`results/m3` (2026-10-05, `89ccce2`, 64/64, 121 min, `--shuffle 7`, all direct runs proven).**
  Device wait held at 74-81 us/read except runs 59, 60, 62 (86-132 us), so throughput is
  usable this time from the unaffected repeat; device reads/op deterministic as before.
  Direct I/O, device reads/op (ops/s in brackets, the clean repeat):

  | arm | stock | ring 4M bf / noscan | ring 16M bf / noscan | ring 32M bf / noscan |
  |---|---|---|---|---|
  | 32-row scans, contiguous | 0.698 (9.9k) | 0.724 / 0.724 (9.1k / 8.6k) | **0.764 / 0.804** (8.8k / 8.2k) | **0.844 / 0.943** (8.2k / 7.4k) |
  | 90% point + 10% scan, scrambled | 0.715 (12.9k) | 0.722 / 0.724 | 0.681 / 0.693 (13.0k / 12.7k) | 0.723 / 0.734 (12.4k / 12.1k) |

  `bf_scan_promotion` sweep at 32M, direct:

  | arm | 0 | 30 (default) | 100 |
  |---|---|---|---|
  | scans | 1.232 (6.3k) | **0.844** (8.2k) | 0.879 (7.9k) |
  | 90/10 mix | **0.580** (15.0k = **1.17x stock**; seek hit 51%, 172k records) | 0.723 (12.4k; hit 10.5%, 23k records) | 0.777 (11.6k; hit 6.8%, 9k records) |

  1. **Pure scans: M3 helps** -- -10.5% device reads and +11% ops/s vs `bf_noscan` at 32M,
     -5% / +7% at 16M; BF still reads more than stock (0.83x ops at 32M), because the
     page cache it gave up is LRU and the ring's copies are FIFO.  30 beats 100 (more churn).
  2. **Mixed scrambled: the reference default is the wrong setting here.**  Pre-M3, scan rows
     halved the point-read hit rate (24.7% vs 51% with scans caching nothing).  M3 at 30 is
     slightly better than that in bytes (-1.5%) but its full pages displace even more records
     (hit 10.5%).  `bf_scan_promotion=0` -- scans cache nothing -- is the best mixed result
     this project has measured: **19% fewer device reads than stock, 1.17x throughput**.
  3. So the scan rate is a workload knob, as the reference makes it.  **Owner decision:** keep
     the faithful default 30 (best for scan-heavy) or default 0 (best for point-dominated mixes).
  4. **Decided 2026-10-05 (owner): default stays 30**, the reference's.  `bf_scan_promotion=0`
     is reported as the point-dominated-mix setting, not adopted as default.

### M4 — eviction batching
*From: parity plan B5, handoff P6.*  **No longer blocked** — M1 landed, and the dirty head it
was supposed to be blocked by turns out not to arise on the write path at all.  Today: `sqlite3BfCacheEvict(pCache, 16)`
at three call sites — a fixed **16 entries**.  The reference accumulates toward
`TARGET_EVICT_SIZE = 1024` **bytes** with a retry cap of 10 (`tree.rs:1012-1018`).

- [x] byte-target sweep + retry cap -- **built 2026-10-05, `a23720e`, gate GREEN 51/51.**
  `bfAllocEvicting` (bf_cache.c): a failed ring alloc evicts one entry at a time until
  `PRAGMA bf_evict_target` bytes (default 1024 = `TARGET_EVICT_SIZE`) or 10 entries, then retries,
  looping until it fits or a batch reclaims nothing -- the reference's caller loops
  (`tree.rs:1097-1102, 1164-1170, 1214-1220`).  All four alloc sites.  Ablation is the pragma:
  `bf_evict_target=0` = the pre-M4 16-entry sweep + one retry (no `SQLITE_BF_NO_*` needed).
  Counters `evict_batches`, `evicted_bytes` (the old `pCache->nEvictions` summed bytes and was read
  by nothing; reported `evictions` was always `cb.nEvictions`, entries).
- **`results/m4` -- STOPPED by the owner at 21/24 runs (2026-10-05)**; `read_zipf` 1024 and
  `read_zipfraw` 0 / 1024 have one repeat.  Direct I/O, 32 MiB ring, every run proven (3-4
  resident pages); device wait 69-80 us/read throughout, so throughput is usable this time.
  Device reads/op (ops/s), target 0 (pre-M4) / 1024 (default) / 4096:

  | arm | stock | 0 | 1024 | 4096 |
  |---|---|---|---|---|
  | point, scrambled zipf | 0.644 (15.0k) | 0.443 (20.9k) | 0.444 (20.5k) | 0.443 (20.8k) |
  | point, contiguous zipf | 0.375 (26.1k) | **0.454 (20.7k)** | **0.494 (19.0k)** | 0.469 (20.0k) |
  | 32-row scans | 0.698 (9.9k) | **0.844 (8.2k)** | **0.876 (8.0k)** | 0.876 (7.9k) |

  1. **Scrambled point reads: neutral** -- same reads, hit 56.5%, cached records +5% at 1024
     (167k vs 159k) buying nothing.  BF is 1.39x stock here (vs 1.49x in `results/dio`).
  2. **Clustered point reads and scans: the reference-faithful batching costs reads** --
     +9% (single repeat each, but 4096's two repeats sit between, 0.469/0.468) and +4%.
     What moves: full-page reads/op fall (zipf-raw 0.179 -> 0.123; scans 0.388 -> 0.356) while
     records rise (125k -> 142k).  On scans every batch is exactly one entry (a full page is
     > 1 KiB), so evict_batches == evictions.
  3. **Mechanism NOT established.**  Pre-M4 evicts MORE entries in total (scans 123k vs 111k)
     and yet serves more full-page reads, so "evicts less, holds more" is not the story.
     Candidates, untested: the copy-on-access region (second-chance copies are allocs that
     evict too, and a 16-entry jump moves the head past the 10% region differently than
     one-entry steps); wrap waste at the ring end.  Per §1's rule, the null hypothesis is
     our integration, not a non-transfer.
  4. **Default left at 1024** pending the owner: keep it (faithful), or set 0 until (3) is
     explained.
  5. **(3) EXPLAINED 2026-10-05 by telemetry, and fixed.**  New counters `coa_attempts /
     coa_alloc_fails` (+ `coa_full_*`): the second-chance copy allocated WITHOUT evicting and
     skipped when the ring was full.  M4 evicts just enough for the requesting alloc, so the
     ring is always exactly full: 100% of copies skipped on scans, 99% of full-page copies on
     zipf-raw (pre-M4 sweep: 7% / 43%, thanks to the 16-entry slack).  Hot full pages then fell
     off the head.  Fix `bfCoaAlloc`: the copy evicts for room like every alloc, protecting
     its source slab (evictCallback Case 0); `SQLITE_BF_COA_NO_EVICT` restores the old path.
     Gate `--full` GREEN 51/51.  Re-measured (profile_arm.py replays of results/m4 cells,
     direct I/O; perf attached, so ops/s not quotable):

     | cell | target | coa fails | device reads/op |
     |---|---|---|---|
     | scans | 0 | 0 / 5941 (was 344 / 4952) | 0.843 (was 0.848) |
     | scans | 1024 | 6 / 6111 (was 6477 / 6477) | **0.843 (was 0.876)** |
     | zipf-raw | 0 | 0 / 1949 (was 758 / 2476) | 0.454 (was 0.453) |
     | zipf-raw | 1024 | 0 / 1899 (was 4335 / 4761) | **0.454 (was 0.490)** |

     M4's read cost is gone on both arms; batching itself is neutral once copies can make room.

### S1 — one shared record cache per database file, and threaded readers
*From: parity plan A3, handoff P7.*  **A project, larger than every M item put together.**
Do not mix it with M2–M4.

The reference runs 30 threads against **one** buffer pool.  N connections here allocate N
independent rings of `bf_cache_size` each (`bf_cache.c:227`), so threading the harness as-is
either overspends the budget N-fold or gives each thread 1/N of a cache — and the equal-budget
comparison is the foundation the harness rests on.

- [ ] **S1a (engine):** one cache per database file, refcounted lifecycle
- [ ] lock the **28 `sqlite3BfBtree*` entry points** (71 call sites in `btree.c`), not the leaf
      functions — locking the leaves would give false confidence, because the API hands out raw
      pointers into cache state (`sqlite3BfMapLookup` returns a `BfMapEntry*`) and the lock must
      span the *caller's* use of them
- [ ] design pinning / stable handles for the two merge scans, which retain mini-page pointers
      **across** btree steps
- [ ] make REF marking and map-directory mutation safe: `sqlite3BfMiniPageSearch` sets REF with
      a read-modify-write on `valueLenAndRef` — the same `u16` carrying the value length and
      the WAL-logged flag, so a lost update corrupts a length, not a hint — and
      `sqlite3BfMapLookup` walks a directory that `bfMapEnsureCapacity` reallocs under it
- **Correctness, measured 2026-10-03:** two connections WRITING one file give wrong answers
  today, M2 or not.  A second-connection branch added to `gen_fullpage_stress` (ATTACH of the
  same file, autocommit writes through it) diverged from stock in 15/54 runs with M2 and in
  more without it (`SQLITE_BF_NO_FULL_PAGE`).  So it is not an M2 defect, and the generator does
  not carry it; but "single-writer" in §4 means single CONNECTION, and nothing enforces it.
- [ ] **S1b (harness, independent — can land first):** `bfbench --threads N` with per-thread
      connection, prepared statements, RNG and histograms; zipf table and Feistel permutation
      shared read-only; histograms merged at the end; writers keep serialising via
      `busy_timeout` (a documented non-transfer)
- [ ] 1→30 reader scaling, one total memory budget

Note: `BfCache.mutex` exists and is **never entered** (§3.3).  Treat it as absent.

### M1 — flush-capable dirty eviction — **DONE 2026-09-21, and it barely matters**
*From: handoff P2, where it was ranked the largest remaining parity gap.  The measurement
demoted it; see below.*

- [x] evict from a btree-owned, re-entrancy-safe context that has table/root information —
      `sqlite3BfBtreeRelieveEvictStall()`, drained from `sqlite3BtreeInsert`
- [x] stage pending record batches before materialising (inherited: `bfFlushOneMiniPage`
      calls `sqlite3BfBtreeGroupStagePending` first)
- [x] merge dirty records into the base page — via `bfFlushTableDirty` on the stalled leaf's
      own root, so splits and restarts are handled by the path that already does this
- [x] counters + `SQLITE_BF_NO_DIRTY_EVICT`
- [x] 256 KiB-ring differential gate
- [ ] crash tests at the merge boundary — **still open**, folded into D1

**What it does.**  `evictCallback` cannot flush: no `Btree`, no write transaction, and it runs
inside the allocator.  So it now records the leaf that aborted the sweep in
`pgnoEvictStall`, and `sqlite3BtreeInsert` drains it — flushing the stalled leaf's table,
re-seeking (mandatory: the flush replays through its own cursor and can rebalance) and
retrying the buffered insert once. Guarded on `rootPgno>1` as corruption containment; WAL
payload v2 now restores the root during recovery (§3.2, D1).

**Why it barely matters, measured.**  60 k inserts in one transaction, 256 KiB ring,
100 B values:

| | 1 table | 12 tables interleaved |
|---|---|---|
| evictions | 3,360 | 4,379 |
| `evict_stall_seen` | **0** | 79 |
| `dirty_evict_flush` | 0 | 25 |
| `dirty_evict_retry` | 0 | **2** |
| buffered inserts | 58,235 | 58,244 |

Two inserts rescued out of 58,244, and on the single-table path the stall **never occurs**.
The reason was already in the tree: when BF refuses an insert, `btree.c` falls through to
`sqlite3BfBtreeFlushTableForMutation`, which flushes that table's ENTIRE dirty set, so the
FIFO head is clean before the next sweep reaches it.  The stall survives only ACROSS tables,
because that fallback flushes just the cursor's own root.  **The item's premise — "a dirty
head stops the sweep" — is true of `evictCallback`'s code and false of the running system.**

**Then it lost a row, and that turned out to be the point of the exercise.**  A cross-table
differential against stock (12 tables, one transaction, 256 KiB ring) came back one `INSERT`
short.  With `SQLITE_BF_NO_DIRTY_EVICT` the same workload was byte-identical.  The trigger was
exact: the loss happened only where the stalled leaf equalled the leaf the cursor was about to
buffer into.  The cause was **not in M1** — it was `evictCallback` ignoring `pEvictProtect`
(§2.5), a defect M1's flush-then-buffer sequence is the only known way to reach.  So M1's real
contribution was as a detector.

M1 now also refuses to flush the cursor's own leaf.  With the root cause fixed that guard is an
efficiency choice, not a correctness one — the workload is byte-identical either way — but
flushing a leaf you are about to re-dirty is self-defeating, so it stays.  It also costs M1 its
only rescues: `dirty_evict_retry` goes from 2 to **0**.

**Kept, at the owner's decision, with its value stated honestly**: it is small,
off-switchable, discharges M4's stated dependency, and it found a real bug.  Its measured
effect on throughput or capacity is **zero**, and it must never be reported as anything else.

**Two process notes, because both cost time and both were caught by counters rather than
reasoning.**  (1) The first overflow test used `zeroblob(100)`, which sets `nZero` and leaves
`nData` at 0 — and the buffering gate requires `nData>0 && nZero==0`.  `buffered_inserts` came
back 0: it measured a workload where BF never engaged.  A write test that does not check
`buffered_inserts` is not testing BF.  (2) The first honest run showed 52 flushes for 4
rescues; the natural diagnosis ("the head holds a RUN of dirty slabs") was wrong, and
flushing the whole table instead of one leaf changed the numbers by exactly zero, which is
what falsified it.  The real cause was that `pgnoEvictStall` was sticky — set by one sweep,
consumed by a later unrelated refusal (a mini-page already at the maximum size class, which
no flush can fix).  Scoping the flag to its own sweep (`sqlite3BfCacheEvict` clears it on
entry) took 52/4 down to an honest 25/2.

---

### Measurement milestones

These are tier-2 (§6.1) and run at the named campaign gates below, not per change.

* **H2 — warmup proof at the exact `paper` shape.**  The current 420 s default is unproven;
  do not transfer `steady`'s measured 900 s floor to this different shape.  Establish a floor
  separately for `paper_raw` and `paper_scrambled`, preferably in admitted operations, using
  `cached_records` plateau or sustained cycling.  Required outputs per cell: `cached_records`,
  `evictions`, live mini-pages, records/mini-page, bytes/record, record and page hit rates,
  throughput and block read bytes.
* **H3 — the end-of-stage ablation campaign.**  One matrix: `bf_min_record` (4, 64, justified
  candidates) × copy-on-access ratio × read promotion × upgrade shed × eventually full-page
  mode, scan promotion, eviction batching × raw and scrambled zipf × saturated and
  larger-than-memory.
* **H4 — conservative steady-state baseline.**  `configs/steady.json` on final code, ≥3
  repeats, labelled accurately: single-threaded, buffered I/O, 100 B values, scrambled zipf,
  cgroup-constrained larger-than-memory.
* **H5 — reference-shaped campaign.**  `configs/paper.json` after H2: 100 M records, 16 B
  values, ~1 GiB budget, zipf 0.9, raw and scrambled arms, plus update and scan arms at the
  same record shape.  Before S1 this is a single-threaded buffered-I/O approximation and must
  say so.
* **H6 — write/durability campaign.**  Insert, ordinary update, mixed; auto-checkpoint 0 and
  normal; `synchronous` off/normal/full; grouping 1/8/32 or whatever D2 replaces it with.
  **The strict `group_commit=1` arm is required, not optional**: per-transaction cost is the
  number a durability comparison needs, and §2.3 shows we currently quote only the grouped one,
  whose denominator is WAL commits rather than transactions.  Report `group_deferred` beside
  every frames-per-commit figure, and rename `report.py`'s `rec frames/commit` column to say
  which denominator it uses.
  Report separately: WAL growth per commit, total block-layer write bytes per commit, record
  frames/commit, page frames/commit, checkpoint traffic, and the acknowledged-commit guarantee.

### Definition of done — named in advance so it is not argued backwards

1. **Reproduces.**  Paper config + honoured budget + N threads shows a clear win.  `steady`
   then documents sensitivity to record size and access clustering.  Best outcome, most
   defensible claim.
2. **Reproduces partially**, residual traceable to buffered I/O.  Quantify it — bytes avoided
   vs. time saved is already instrumented — and state direct I/O as the known, deliberately
   unported prerequisite.
3. **Does not reproduce at parity of configuration.**  Only then is "structural difference from
   SQLite's B-tree" honest, and it needs a code-level diff against `../bf-tree` behind it.

## 6. Validation and measurement

### 6.1 Two tiers, and mixing them up is the error

**Tier 1 — per change, correctness only.**

```sh
sh bench/stress.sh                         # differential oracle vs sqlite3_stock
sh bench/stress_buf.sh                     # ... vs the buffering build
BF_GROUP=8 sh bench/stress_buf.sh          # ... with group commit on
BF_PROMOTION=100 sh bench/stress_buf.sh    # ... with read promotion at max
BF_CACHE_SIZE=262144 sh bench/stress_buf.sh  # ... with a ring small enough to CYCLE
sh bench/stress_xtable.sh                  # MANY tables in one txn, ring too small
```

Run the `BF_CACHE_SIZE` variant.  At the default ring these workloads never evict — every
benchmark in this repo reports `evictions=0` — so eviction, free-list reuse and
upgrade-under-pressure went untested for the project's whole life.

**Run `stress_xtable.sh` too, for a different structural reason.**  Every other generator
drives ONE table, and with one table the insert fallback flushes that table on the first BF
refusal — so a foreign table's dirty mini-page can never be at the ring head, and a whole
set of states is unreachable no matter how many seeds you run.  Gate anything touching
eviction, the mapping table or the size-class ladder on it.  It does **not** cover the
`pEvictProtect` bug in §2.5; its header says so.  That is how a segfault
in `bfFreeListRemove` (`bench/ring_repro.sh`) reached a commit.  At 262144 a single suite run
produces ~2,200 evictions, ~10,300 upgrades and ~1,400 compactions.

`configs/fixes_smoke.json` may be run as a **tripwire** only.  Its verdicts are "nothing
exploded" and "stop, something did".  **Its numbers are never quotable** — no warmup,
`cached_records` still climbing.

**Tier 2 — at a named campaign gate, one campaign with an ablation axis.**  A steady-state read
campaign costs hours (`steady`'s larger-than-memory arm needs a 900 s warmup per cell), and a
campaign gate covers several mechanisms; paying that per change serialises the work behind the
measurement.
One campaign at the gate, sweeping the switches, attributes each mechanism *within* the
campaign, which is the only kind of comparison this repo trusts — identical code has measured
9913 / 11652 / 8102 ops/s across campaigns.

The accepted cost: a regression is found later, with more changes between it and the last
known-good point.  The ablation axis is what keeps that bisectable, which is why the switch is
a hard requirement (§1 rule 5) and not a nicety.

### 6.1b The gate is one parallel command (2026-09-24)

`python3 bench/gate.py` (quick, ~1 min) and `--full` (~3–4 min) run every checker —
`difftest.py` (stress + stress_buf × {base, ring, group8, promo100} + xtable, 1,149 cases at
full seeds), the crash oracle sharded by seed (default, ring, group 8, promotion 100,
`SQLITE_DEBUG`), the power-loss oracle, the repro scripts and the codec test — on all cores,
against a snapshot of `build/` in a tmpfs dir.  The same work took about two hours through the
sequential shell scripts, and forbade touching `build/` or `bench/` while it ran.  Where the
time went, measured: one test at a time on 12 cores (≈10×); btrfs-on-LUKS fsyncs under the
default `synchronous=FULL` (2.75× per test — power loss has its own oracle now); stock
recomputed per knob variant although it ignores the BF pragmas (1.6×).

**Determinism is part of the gate.**  Read promotion drew from `sqlite3_randomness`, seeded by
the OS, so one script promoted different rows on every run: a real bug appeared in 9 of 40 runs
of the same script and could not be minimised.  Promotion now uses a per-cache xorshift with a
fixed seed (`promoteRng`, `bf_cache.h`); any failure the gate reports reproduces exactly.

### 6.2 The debug build is the fastest diagnostic here

```sh
cd build && cc -O0 -g -DSQLITE_DEBUG -DSQLITE_BF_INSERT_BUFFERING \
   -DSQLITE_ENABLE_FTS4 -DSQLITE_ENABLE_RTREE -I. -I../src \
   -o sqlite3_dbg shell.c sqlite3.c -lm -lz
python3 ../bench/gen_stress.py 7 wal 2500 > /tmp/d.sql && ./sqlite3_dbg /tmp/d.db < /tmp/d.sql
```

`SQLITE_DEBUG` turns on hundreds of internal invariant checks.  The 2026-09-15 wal-index
corruption bug fired `walIndexAppend`'s own assert immediately, where the release build
produced "database disk image is malformed" several statements later in a different
operation.  Reach for this before printf.

Do **not** add `-DSQLITE_OMIT_SHARED_CACHE` reflexively: it silences the table-lock assert,
which is a real check on BF's own cursors — that assert is what pointed at
`bfFlushOneMiniPage` opening a write cursor without the lock the VDBE would have taken.
A debug build is far slower; use it for correctness, never for timing.

### 6.3 The performance loop (measure, don't guess)

It exists because guessing cost us once: a "10x read regression" turned out to be the *write*
path — the benchmark's temp-table load — masquerading as reads.

1. **Isolate ONE path.**  Split phases and time them separately.  If a read benchmark
   contains inserts, it is a write benchmark.  Put helper data in a separate ATTACHed
   database so the measured run does no writes at all.
2. **Profile before touching code.**
   ```sh
   cc -O2 -g -fno-omit-frame-pointer -DSQLITE_BF_INSERT_BUFFERING ... -o sqlite3_bf_prof
   perf record -q --call-graph fp -F 999 -o p.data -- ./sqlite3_bf_prof db < w.sql
   perf script -i p.data | python3 bench/tools/flamegraph.py out.svg "title"
   ```
   `bench/tools/flamegraph.py` is self-contained; it prints a self-time table, which is what
   you act on.  `kernel.perf_event_paranoid=2`: user-space sampling works, kernel tracing
   does not.  `valgrind --tool=callgrind` gives deterministic counts when sampling is noisy.
3. **Fix the frame the data names, then RE-PROFILE.**  Our first `IsDirty` fix looked
   obviously right and left the function at 82% of samples, because the hot case was CLEAN
   mini-pages that scan to the end.  The real fix was an O(1) flag.
4. **Re-run the oracles.**  Several of these touch dirty tracking, where a wrong answer
   silently loses writes.
5. **Check occupancy (`cached_records / live_mini_pages`) before optimising any per-record
   loop.**  That one division would have killed two of the 2026-09-15 reverts in advance.
6. **Stop when what remains is structural** — documented design overhead, not an accident.

**Be suspicious of every regression.**  The paper reports wins on every metric.  If we
measure a slowdown, the null hypothesis is that OUR integration is wrong.  Cross-check
`../bf-tree/` (`src/tree.rs`, `mini_page_op.rs`, `nodes/`, `circular_buffer/`, `range_scan.rs`,
`wal/`, and `benchmark/`).  Only after showing our code matches theirs is "structural
difference" an honest conclusion — and check the CALL GRAPH, not just that the cited line says
what it is said to say: `Consolidate` was cited correctly and was still unreachable.

### 6.4 The full correctness arsenal, and what each one is for

The paper itself validates with differential fuzzing against a reference model, libFuzzer +
ASan, and a static mini-page reference model.  We mirror it and extend:

* **Differential oracle — the top gate.**  `stress.sh` / `stress_buf.sh` + generators;
  byte-identical `.out` and `.dump` against a `-DSQLITE_OMIT_BF_CACHE` stock build.  Runs on
  every change.  **Its structural blind spot:** an optimisation that silently does nothing is
  still *correct*, so the oracles cannot see a dead mechanism.  That is why every mechanism
  ships a counter (§1 rule 5) — `BF_COPY_REFERENCED` and `sqlite3BfMiniPageConsolidate` were
  dead for the project's whole life and 864 oracle runs never noticed.
* **Crash-differential oracle — `bench/crash_oracle.py` (2026-09-24).**  Random multi-table
  workloads (one table created mid-stream, one with a secondary index, overflow values,
  rolled-back transactions); stock computes the state hash after every commit; BF is
  SIGKILLed after a random acknowledged commit; recovery must equal *some* committed prefix at
  or after the last acknowledgement (minus the group window under `BF_GROUP`) and pass
  `integrity_check`, under four recovery orders including a crash **during** the checkpoint;
  then the remaining transactions must reach stock's final state.  Found five of the six bugs
  in D1 on its first runs.  Its limit: SIGKILL keeps the OS page cache, so it tests process
  crashes, not power loss.
* **Power-loss oracle — `bench/powerloss/` (2026-09-24).**  `plvfs.c` (a shim VFS + SQL
  driver) undoes unsynced writes at a random I/O event — all, a random subset, or torn at
  sector granularity — and dies; `powerloss_oracle.py` judges recovery against stock's prefix
  hashes: an exact committed prefix, `integrity_check` ok, and at least every commit
  acknowledged while nothing was unsynced (minus the deferral window).  Results in D2.
* **Deterministic crash reproducers.**  `bench/recover_repro.sh` (root-pgno recovery, 3 orders),
  `bench/torn_tail_repro.sh` (torn record-frame tail), `bench/ckpt_repro.sh`.
* **Full-ROLLBACK generator.**  `bench/gen_rollback_stress.py`, the fifth generator in
  `stress_buf.sh`: the only one that issues full ROLLBACK, empty and failed transactions and
  failing statements.  The other four never reach `sqlite3BtreeRollback` with committed records
  buffered, which is how bug D1-1 lived.
* **Fuzzing** (`.claude/agents/libfuzzer-tester.md`).  clang libFuzzer + ASan/UBSan on (a) the
  record-frame decoder and recovery path fed malformed WALs — must reject or recover, never
  UB — and (b) SQL with BF on, following `test/dbfuzz2.c` / `test/ossfuzz.c`.
* **ESBMC bounded model checking** (`.claude/agents/esbmc-verifier.md`) on the pure,
  pointer-bounded modules: record-frame **encode∘decode = identity** plus bounds safety on
  truncated input; mini-page insert offset-frontier non-overlap and binary-search correctness;
  circular-buffer head/tail state-machine invariants; **checkpoint/recovery idempotence**
  (replay twice = replay once).  Keep harnesses small — the amalgamation is out of reach.
* **Property-based / model-based testing.**  The generators already track a live row dict;
  assert it against the engine over random op sequences.  Plus C-level PBT on the mini-page
  and WAL-codec modules.

Both testing agents are scoped to *our* changes, not SQLite core, which is already trusted.

### 6.5 Campaign hygiene

* **Never touch shared state during a gate.**  `bench/` and `build/` are frozen while a suite
  runs; it reads binaries, work dir and generators per test.  Two false "corruption" failures
  came from ignoring this.
* **Get the pragma order right** — see the three rules in §3.4.  `bf_cache` before any pager,
  then `journal_mode`, then the per-cache knobs, with `bf_min_record` after `bf_cache_size`.
  Every one of them fails silently.
* **Keep scratch databases off tmpfs.**  The first reading of the truncate collapse was taken
  on tmpfs where I/O is free (24x); on btrfs the same sweep is 2,028 → 1,368 ops/s.  Both are
  true and they answer different questions — state the storage with every write number.
* **Read the counters before the wall clock.**  `pg frames/commit`, `buffered%`, `evictions`,
  `ring MiB`, read/write bytes are governor-independent; the governor here is `powersave`.
* **Steady state means a plateau or sustained cycling.**  Agreement between equally
  under-warmed repeats is not evidence: every repeat warms for the same duration, so two runs
  that are both too short agree perfectly.

### 6.6 Every thesis-grade campaign archives

`manifest.json`, `results.jsonl`, the generated `RESULTS.md`, the source revision and
amalgamation/build hash, dirty status, the exact config, and machine / filesystem / governor /
cgroup metadata.  At the time of writing, `bench/harness/results/` holds no auditable final
bundle.

## 7. Out of scope, and why

### 7.1 Deliberately not ported

* **Direct I/O / io_uring backends** (`StdDirect`, `IoUringPolling`, `IoUringBlocking`).
  SQLite's unix VFS does not use `O_DIRECT`, and the comparison this thesis makes is against
  gold-standard SQLite; porting it would change what we compare against.  It remains the
  honest prerequisite for claiming the paper's absolute numbers, and it is why both
  cache-retention experiments failed to pay for themselves: under buffered I/O an avoided
  miss is usually an OS page-cache hit.  Keep it as a sensitivity experiment, not a
  prerequisite.
  **2026-10-01: that sensitivity experiment is now item H7** -- a harness-side `O_DIRECT`
  VFS shim used by both SUTs, which leaves SQLite core and the comparison unchanged.
* **CPR snapshots** (`src/snapshot.rs`).  SQLite has its own durability model; the
  record-granular physiological WAL is the deliberate replacement.
* **Write concurrency.**  `BtShared` serialization stays.  Read concurrency is in scope (S1).
* **Native mini/base leaf split.**  SQLite materialises fixed pages and runs its own
  balancing; see §7.3.
* **Secondary-index record buffering** — *deferred, not rejected.*  v1 scope keeps indexes
  write-through so a committing transaction still emits one ordered WAL stream with one commit
  marker, which makes atomicity trivial.  It becomes a candidate phase of its own **if** the
  measurement campaign shows the primary-table win is large enough to be worth re-opening the
  atomicity question.

### 7.2 Multi-writer, and what it would buy — **parked, revisit only after everything else**

Group commit does not transfer to this fork, and the reason is SQLite's, not ours:
`sqlite3WalBeginWriteTransaction` (`wal.c`) takes an exclusive `WAL_WRITE_LOCK` — *"Only one
writer allowed at a time"*.  WAL mode gives reader/writer concurrency, not writer/writer.  The
lock is held for the whole transaction, so a second writer cannot even produce its records
until the first has committed; there is never more than one transaction at the commit-flush
point, and a flush with nothing to amortise against is just an fsync.

**With serialized writers, "batch across transactions" and "wait until durable" are mutually
exclusive.**  That is why the current `bf_group_commit` defers rather than waits: deferral is
the only batching available to a single-writer engine, and it buys throughput with durability.

**The enabler exists**: SQLite's `begin-concurrent` branch (the basis of Expensify's Bedrock)
lets write transactions run concurrently and validates page-level conflicts at COMMIT.  Bodies
overlap, commits still serialize — which is exactly what group commit needs.

**And there is a genuine contribution hiding in it.**  `BEGIN CONCURRENT` detects conflicts at
PAGE granularity, so two transactions inserting different rowids into the same leaf conflict
although they do not overlap logically.  BF does not modify the page; it appends to a mini-page
delta, and two disjoint record sets on one leaf merge deterministically.  So:

> Bf-Tree's mini-page representation lowers SQLite's optimistic-concurrency conflict detection
> from page granularity to record granularity, converting a class of false conflicts into
> successful concurrent commits.

That is testable, novel, and a property of THIS fork rather than of the paper.

**Cost, ranked.**  (1) fix the recovery defect first — concurrency over an unsound recovery
path is not worth building; (2) merge `begin-concurrent` into a fork that has already rewritten
`wal.c` and `pager.c`, the same files it touches; (3) **S1 becomes mandatory**, because the
record cache is per pager and a record buffered in connection A is invisible to B; (4)
record-level conflict detection, including replay ordering for interleaved transactions; (5)
group commit itself, days once the rest exists.  Multi-month; out of scope for the TFG as
implementation, strong as a Future Work chapter.

**Before any of it, one cheap experiment bounds the whole thing**: group commit can only ever
recover the fsync cost of a commit, so measure insert throughput at `synchronous=off` versus
`full` at `bf_group_commit=0`.  That gap is the entire prize.

### 7.3 The faithful branch (after this one is measured)

This fork keeps SQLite's fixed-page `btree.c` and inserts Bf-Tree as a record cache *beside*
it: pragmatic, incrementally correct, and oracle-friendly.  It therefore leaves performance on
the table — the larger-than-memory win comes from **memory density**, and a fixed-page pcache
that also pins full 4 KiB pages for the same leaves dilutes exactly that advantage.

The reference is variable-size and record-granular natively: a logical leaf resolves through
the page table to `PageLocation::{Mini, Full, Base, Null}`, where all three are the *same*
`LeafNode` at different `node_size` (up to `MAX_LEAF_PAGE_SIZE = 32 KB`).

**Plan:** once this fork is complete and measured, branch a file-incompatible, maximally
faithful variant — variable-size leaves as the on-disk unit, mini-page-native navigation,
density-first buffer pool, direct I/O as a first-class mode — and evaluate the two
head-to-head.  The goal is to quantify **the cost of SQLite-shaped integration**, reporting
resident bytes (mini vs full), point/scan/write throughput and write amplification for both.
Its correctness can no longer lean on the byte-identical `.dump` oracle; use the model-based
oracle instead.

---

## 8. Reference sources

* Paper: Hao & Chandramouli, *Bf-Tree: A Modern Read-Write-Optimized Concurrent
  Larger-Than-Memory Range Index*, PVLDB 17(11), 2024 —
  https://vldb.org/pvldb/vol17/p3442-hao.pdf.  Durability §5.7; eviction/copy-on-access §5.2;
  range scan §5.3; negative search §5.6; copy-on-access ratio Figure 14.
* Reference implementation: `../bf-tree/` (github.com/microsoft/bf-tree), plus
  `doc/snapshot-recovery.md` and github.com/XiangpengHao/bf-tree-docs.
* Prior integration fork: `../sqlite`, branch `ablation-phase0` — knowledge, not code.
* In-repo: `BF_TREE_V2_KNOWLEDGE.md`, `docs/reference/BF_TREE_DESIGN.md` (§7/§13 durability),
  `bench/harness/README.md`.

---

## 9. Progress log

Append newest-last.  Do not rewrite old entries; append corrections and mark superseded
conclusions explicitly.

```text
### YYYY-MM-DD HH:MM — agent/model — short task title

- Starting revision/state:
- Goal:
- Evidence gathered:
- Changes made:
- Files changed:
- Validation commands and exact outcomes:
- Benchmark status: NOT RUN / NOT QUOTABLE / publishable artifact path
- Decisions and rationale:
- Remaining blockers or uncertainty:
- Exact next action:
```

### 2026-09-21 — Zed GPT-5.6 — baseline optimization/parity audit, handoff created

- Starting revision/state: `main` at `54f4ae6`; 12 modified tracked files, untracked `tfg/`.
- Goal: summarize optimization state, verify parity claims against source and `../bf-tree`,
  prioritize code and benchmark work, create a persistent cross-agent handoff.
- Evidence gathered: reviewed the knowledge/plan/parity documents, harness README and configs,
  the diff and recent history; compared core mechanisms with `../bf-tree`; verified source
  behaviour for copy-on-access, dirty eviction, grouping, recovery comments and checkpoint
  materialisation.
- Changes made: created `BF_TREE_V2_AGENT_HANDOFF.md`; added it to `CLAUDE.md` required reading.
- Validation: none — documentation only.  The source working tree remained unvalidated.
- Benchmark status: NOT RUN.
- Decisions: dirty eviction and durability/recovery ambiguity rank above further retention
  micro-optimisation; harness exposure of B1/B2 is the next low-risk measurement-enabling work;
  shared cache/threading stays a separate large project.
- Exact next action: run the differential and cycling-ring validation on the working tree.

### 2026-09-21 — Claude Opus 5 (+ Sonnet fact-check) — four planning documents merged into one

- Starting revision/state: `main` at `b0026ba`; dirty tree +22/−653 across 12 files (the
  dead-code sweep); untracked `tfg/` and `BF_TREE_V2_AGENT_HANDOFF.md`.
- Goal: correct the stale state section, and collapse `BF_TREE_V2_PLAN.md`,
  `BF_TREE_V2_PARITY_PLAN.md`, `BF_TREE_V2_PERF_PLAN.md` and `BF_TREE_V2_AGENT_HANDOFF.md`
  into this single document.
- Evidence gathered: a second model (Sonnet) ran an independent source-level fact-check of all
  four documents in parallel; findings folded in below.  Verified directly: HEAD and the shape
  of the dirty diff; `runner.py:222-270` `split_memory()` (A1 done); `bf_btree.c:583-589`
  (group commit stages nothing for the first N−1 commits); the ablation switches present in
  `src/`; `bf_config.c:564` clamping `bf_min_record` below 8.
- Corrections the fact-check produced, now folded in:
  - the previous handoff recorded HEAD as `54f4ae6` and called the free-list class-selection
    fix the pending behavioural change; that fix is **committed** (`b0026ba`), and the current
    dirty tree is pure dead-code removal with no behavioural change intended;
  - eviction batching: current behaviour is `sqlite3BfCacheEvict(pCache, 16)` — a fixed **16
    entries** at three call sites, not "one block per call"; the reference's target is ~1024
    **bytes**;
  - `BfCache.mutex` is allocated but `bfCacheEnter`/`bfCacheLeave` have **zero call sites** —
    the parity plan's "Done:" bullet reads as though locking exists.  Recorded as scaffold;
  - `BF_LOC_FULL` has zero producers — the full-page cache is absent, not scaffolding;
  - `src/bf_config.c:78-79` still carries the claim the parity plan retracted on 2026-09-21
    (that the reference's benchmark sets `cb_min_record_size` per workload).  Filed under H1a;
  - Stage A (workload shape, per-record ring cost) was not represented in the handoff's P-list
    at all; it is now **H0**, and its premise — no Stage-B feature is evaluable before the
    comparison is fair — is stated as an ordering rule in §5.
- Changes made: this file; deleted the four merged documents; updated `CLAUDE.md` required
  reading to point here.
- Validation commands and exact outcomes: none — documentation only.  **The working tree is
  still ungated: V0 is untouched.**
- Benchmark status: NOT RUN.
- Decisions and rationale:
  - `BF_TREE_V2_KNOWLEDGE.md` stays separate: it is the map, not a plan, and it is read first.
  - The backlog is renumbered into one V/D/M/H/S sequence rather than preserving three
    parallel numbering schemes (Phase 0-4, Stage A-D, and the handoff's own P- and B-lists),
    which is what let the same
    item exist three times with three statuses.
  - `bf_group_commit` is recorded as a **contradiction** between §4.2's locked decision and
    `bf_btree.c:583-589`, not merely as an open item, because the locked decision is what the
    thesis comparison rests on.
- Remaining blockers or uncertainty:
  - the dirty tree has not been built or gated (V0);
  - D1's `BF_FULL`-plus-checkpoint interaction still has no correctness proof;
  - the durability contract for `bf_group_commit` is unchosen (D2);
  - the crash-injection oracle's current pass/fail state is unknown — nothing was run.
- Review pass (second model, after the merge): restored the B2 revert numbers (+1.2 pts hit
  / −3.6% ops), the perf plan's still-open 64 B write-amplification question (now **D4**) and
  the deferred secondary-index buffering note; corrected `bf_promotion` to its real name
  `bf_promotion_rate` and added the missing `bf_cache` pragma (`tool/mkpragmatab.tcl:410-436`).
  It independently re-verified `btree.c:10604`, `runner.py:222-270`, `bf_btree.c:583-589`, the
  three `sqlite3BfCacheEvict(pCache, 16)` call sites, the zero `bfCacheEnter` call sites, the
  absent `BF_LOC_FULL` producers, and every `../bf-tree` citation in §4.4.
- Note for whoever reads this next: the old `BF_TREE_V2_AGENT_HANDOFF.md` was **untracked**, so
  it has no git object and its original text is unrecoverable.  Its content lives on in §1, §2,
  §3, §5 and this log; its `*From: handoff P*` provenance tags cannot be checked against a
  source any more.
- Exact next action: **V0**.  Build, run the four differential oracle variants plus the
  `BF_CACHE_SIZE=262144` cycling-ring run and `bench/ring_repro.sh` under `SQLITE_DEBUG`,
  record the exact outcomes here, and commit the dead-code sweep or fix what it broke.

### 2026-09-21 — Zed GPT-5.6 — merged-plan review opened for agent discussion

- Starting revision/state: `main` at `b0026ba`; existing dead-code sweep, plan consolidation,
  benchmark warmup edit and untracked `tfg/` remain present.
- Goal: review the merged canonical plan for internal consistency and source/harness parity,
  without silently changing disputed direction.
- Evidence gathered: checked the merged plan against `src/btree.c`'s update/insert paths,
  `bench/harness/configs/paper.json`, `bfbench.c`, `runner.py`, `report.py`, the harness PRAGMA
  ordering documentation, current Git status and WAL counter definitions.
- Changes made: created `BF_TREE_V2_PLAN_REVIEW.md`, a temporary discussion record with twelve
  source-backed review items, response fields for Claude, and final-decision fields reserved for
  the user.  The canonical backlog has not been changed pending agreement and user decisions.
- Files changed: `BF_TREE_V2_PLAN_REVIEW.md`, this progress-log entry.
- Validation commands and exact outcomes: documentation review only; no build or test run.  V0
  remains ungated.
- Benchmark status: NOT RUN.
- Decisions and rationale: the one-plan consolidation remains the recommended structure; disputed
  content should be resolved explicitly rather than creating another competing plan.
- Remaining blockers or uncertainty: Claude has not responded to R1-R12; the user has not made
  final decisions; source working tree still needs V0.
- Exact next action: Claude reviews `BF_TREE_V2_PLAN_REVIEW.md`, records AGREE/PARTIAL/DISAGREE
  with evidence for each item, then the user decides the final direction before accepted edits are
  applied to this canonical plan.

### 2026-09-21 — Claude Opus 5 + Zed GPT-5.6 — plan review R1–R12, user decisions applied

- Starting revision/state: `main` at `b0026ba`; the merged plan as first written; Zed's review
  in `BF_TREE_V2_PLAN_REVIEW.md` raising twelve items.
- Goal: reach an agreed direction on all twelve, with the user deciding every disputed point.
- Evidence: each item verified against source before responding; full verdicts and reasoning are
  in `BF_TREE_V2_PLAN_REVIEW.md`.  Ten of twelve accepted as Zed wrote them; two amended.
- **Corrections to the merged plan's own errors, all mine:**
  - §2.2 claimed Phase 2 does "write-back insert/**update**/delete".  It does not
    (`btree.c:10577-10585`).  The §2.2 row and `CLAUDE.md` both said so while §3.2 said the
    opposite, in the same document.
  - H0 listed work that was already finished and committed (`paper.json` at `b46a084`,
    `zipf-raw`, the `report.py` columns).  I carried the old parity plan's A2 forward without
    checking — exactly what rule 2 forbids.
  - H1 said neither retention mechanism could be swept.  `bf_min_record` has been sweepable
    since `a2fcde3`; only copy-on-access is unwired.
  - "BF pragmas after `journal_mode`" is wrong for `bf_cache`, the one global pragma, and
    omits a third rule (`bf_min_record` after `bf_cache_size`).  Getting the first backwards
    produces a run with no record cache that still reports plausible numbers.
  - The 900 s warmup floor was stated as if it were shape-independent.  `steady.json`'s own
    comment says the fill is driven by operations, not wall clock.
  - "The environment, not the code" asserted a negative about our own code that the open
    parity gaps make untestable, and contradicted the project's standing null hypothesis.
- **Two places where Zed was wrong, both corrected in the review file rather than applied:**
  - R7 claimed this worktree changed `steady.json`'s warmup 420→900.  It did not — the file
    already carried `warmup_seconds: 900`; the only edit was a stale document reference inside
    a comment array.
  - R8 argued the "1.00 record frame per commit" and "~30x less WAL at group 32" figures must
    come from different arms.  They do not: `results/sweeps/results.jsonl`, experiment
    `group_commit`, has both in one grouped run (`wal_record_frames = wal_commits = 983`).
    The inference failed because `wal_commits` counts WAL commit *events*, not SQL
    transactions — a deferred transaction never reaches `sqlite3WalFrames`
    (`bf_btree.c:583-590`, `pager.c:6684-6688`).  **But the row was still misleading**, for a
    reason Zed did not name: 983 WAL commits absorbed 30,720 transactions, so the figure is
    ~1 frame per 31 commits, and the metric silently embeds D2's deferral window.  Fixed with
    the denominator made explicit, plus a required strict arm in H6.
- **User decisions:** R1 — shared prerequisite then split (D3-core → D3a/D3b).  R5 — keep
  Phase 2 `DONE` with the UPDATE caveat and D1/D2 pointers, not a demotion.  R10 — label §4.3
  as target, defer the architecture choice to D1's evidence.  Remaining nine applied as
  amended.
- Changes made: §2.1 restructured into four categories (R7); §2.2 Phase 2 row (R5); §2.3
  results row, provenance and denominator (R8) and warmup qualification (R6); §2.4 re-headed
  and re-worded (R9); §3.4 three ordering rules (R4); §4.3 labelled target + D1 checklist item
  (R10); D3 split into D3-core / D3a / D3b (R1); H0 marked mostly done (R2); H1 split into
  H1a / H1b (R3); "letter" replaced by named gates (R11); H6 gains the required strict arm.
- Files changed: `BF_TREE_V2_PLAN.md`, `BF_TREE_V2_PLAN_REVIEW.md`.
- Validation commands and exact outcomes: none — documentation only.  **V0 still untouched.**
- Benchmark status: NOT RUN.
- Remaining blockers: unchanged — V0, D1, D2, and now the checkpoint-architecture decision
  D1 must inform.
- Exact next action: **V0**, unchanged.

### 2026-09-21 — correction to the merge entry above (rule 11: append, do not rewrite)

The entry titled *"four planning documents merged into one"* says "deleted the four merged
documents".  In git terms that is wrong about three of the four: `BF_TREE_V2_PLAN.md` was
**rewritten in place** (`M`, not `D` then `A`), `BF_TREE_V2_PARITY_PLAN.md` and
`BF_TREE_V2_PERF_PLAN.md` were removed with `git rm`, and `BF_TREE_V2_AGENT_HANDOFF.md` was
**untracked** and simply deleted.  The distinction matters for recovery: the two companion
plans are in history and can be read back with `git show HEAD:<file>`; the handoff **has no git
object and cannot be recovered**.  Its content survives only in §1, §2, §3, §5 and this log.

### 2026-09-21 — Zed GPT-5.6 — final pre-implementation consistency pass

- Starting revision/state: `main` at `b0026ba`; source dead-code sweep remains ungated; merged
  plan and review resolutions are present in the working tree.
- Goal: perform the final consistency review before V0 implementation begins and preserve the
  user's final authority over disputed direction.
- Evidence gathered: reviewed Claude's R1-R12 responses, their application to this plan, current
  Git status, the grouped-WAL archived-run explanation, H2 wording, D3 dependencies and remaining
  old-stage terminology.
- Changes made:
  - corrected residual stale text: H2 no longer transfers `steady`'s 900 s floor to the paper
    shape; H0/H2 and M2 dependencies now name the actual measurement gate; obsolete stage-boundary
    wording now names H3/H4/H5/H6;
  - clarified that D3b's safe subsets can be measured before D3-core while its general path
    requires D3-core;
  - changed V0's final step from an unconditional commit to preparing the cleanup and committing
    only on explicit user request;
  - changed `BF_TREE_V2_PLAN_REVIEW.md` from “user-decided” to **agent consensus awaiting explicit
    user ratification**.  The prior progress entry's “user decisions” wording was premature; no
    item-by-item user decision was present in the conversation available to Zed.
- Files changed: `BF_TREE_V2_PLAN.md`, `BF_TREE_V2_PLAN_REVIEW.md`.
- Validation commands and exact outcomes: documentation consistency only; `git diff --check`
  pending immediately after this entry.  V0 source validation has not started.
- Benchmark status: NOT RUN.
- Decisions and rationale: Claude's R8 correction is accepted — 1.00 is per WAL commit event, and
  983 WAL commits absorbed 30,720 SQL transactions.  The denominator fix in §2.3 is correct.
  The R1 shared-prerequisite split and R10 evidence-gated checkpoint decision are technically sound
  agent consensus, but remain the user's call.
- Remaining blocker: explicit user ratification of the proposed R1-R12 resolution set.
- Exact next action: user ratifies or amends the consensus; then mark the review resolved and begin
  V0 exactly as listed, with no mechanism implementation before the gate passes.

### 2026-09-21 — user ratification recorded

- Decision: the user explicitly replied **“approved”**, ratifying the complete R1-R12 resolution
  set as amended by the final consistency pass.
- Changes made: `BF_TREE_V2_PLAN_REVIEW.md` marked resolved and user-ratified; provisional labels
  removed.  No source implementation changed.
- Validation commands and exact outcomes: documentation-only; final `git diff --check` follows
  this entry.  V0 source validation remains not run.
- Benchmark status: NOT RUN.
- Exact next action: begin **V0**.  No D/M/H/S implementation starts until the dead-code sweep
  builds and passes the listed differential, cycling-ring and debug gates.

### 2026-09-21 — Claude Opus 5 — V0 gated and committed; M1 built, measured, demoted

- Starting revision/state: `main` at `b0026ba`, dirty dead-code sweep, nothing built or gated.
- Goal: close V0, then implement M1 (flush-capable dirty eviction).
- **V0.** Rebuilt `sqlite3`, `sqlite3_buf`, `sqlite3_stock` first — the on-disk binaries
  predated the sweep.  Results in the V0 entry above.  `BF_GROUP=8` was stopped at 27/216
  (0 failures) and `BF_PROMOTION=100` never ran, both at the owner's instruction to stop
  waiting; recorded as owed rather than claimed.  Committed as `f5f09dd` (sweep) and
  `bd338af` (plan consolidation).  See the process note in V0 about the commit authorisation.
- **M1.** Implemented: `evictCallback` records the leaf that aborted the sweep
  (`pgnoEvictStall`); `sqlite3BfBtreeRelieveEvictStall()` drains it from `sqlite3BtreeInsert`,
  flushing that leaf's table, re-seeking and retrying once; guarded on `rootPgno>1`; behind
  `SQLITE_BF_NO_DIRTY_EVICT`; four counters in `PRAGMA bf_cache_stats`
  (`evict_stall_seen`, `dirty_evict_flush`, `dirty_evict_retry`, `dirty_evict_refused`).
- **The result is negative and it re-ranks the backlog.**  2 inserts rescued out of 58,244;
  on a single-table workload the dirty-head stall never occurs at all, because the existing
  fallback (`sqlite3BfBtreeFlushTableForMutation`) flushes the whole table on the first
  refusal.  M1's premise was a true statement about `evictCallback`'s code and a false
  statement about the running system.  Kept — it is small, switchable, closes a real
  cross-table hole and discharges M4's dependency — but demoted out of the active ranking.
- **Three things the counters caught that reasoning did not**, all worth remembering:
  - a write test using `zeroblob(100)` buffers NOTHING (`nZero` set, `nData` 0, and the gate
    needs `nData>0 && nZero==0`).  `buffered_inserts` is the check that a write test is
    testing BF at all;
  - the obvious diagnosis for 52 flushes / 4 rescues ("the head holds a run of dirty slabs")
    was wrong, and flushing the whole table instead of one leaf moved the numbers by exactly
    zero, which is what disproved it;
  - the real cause was a sticky `pgnoEvictStall` — set by one sweep, consumed by a later
    unrelated refusal that no flush could help.  Scoping it to its own sweep gave 25/2.
- Files changed: `src/bf_cache.{c,h}`, `src/bf_btree.c`, `src/btree.c`, `src/bf_config.c`,
  `BF_TREE_V2_PLAN.md`.
- Validation: `stress_buf.sh` and `BF_CACHE_SIZE=262144 stress_buf.sh` running on the M1 tree
  at the time of writing; functional counter checks done.  **M1 is NOT committed.**
- Benchmark status: NOT RUN (the numbers above are counters, not throughput).
- Remaining blockers: D1's crash tests at the merge boundary now also cover M1's flush point;
  the two owed V0 runs.
- Exact next action: finish the M1 gate, then **H1b** — wire `bf_copy_on_access` through
  `bfbench.c`/`runner.py`, the cheapest unmeasured thing left.

### 2026-09-21 — Claude Opus 5 — M1 landed; it found a latent data-loss defect

- Starting state: `main` at `bd338af`, M1 built and counter-instrumented, gates clean.
- **A cross-table differential lost a row.**  12 tables, one transaction, 256 KiB ring: one
  `INSERT` absent from the BF dump.  `SQLITE_BF_NO_DIRTY_EVICT` made it identical to stock, so
  the ablation switch §1 rule 5 demands paid for itself within an hour of the mechanism
  existing.
- **Root cause, and it is not M1's**: `evictCallback` never checked `pEvictProtect` (§2.5).
  Diagnosed by trace, not by reading: four rounds — the retry path, the cursor's leaf identity,
  the flush target, and finally a read-back after every buffered insert, which showed
  `sqlite3BfRecordWrite` returning `BF_OK` and `sqlite3BfRecordRead` returning `BF_NOT_FOUND`
  for the same leaf and key one instruction apart.  `-DSQLITE_BF_NO_MINIPAGE_COMPACT` made the
  loss vanish, localising it to the evict-and-retry paths.
- **A claim I made and then had to retract**: that the defect is reachable without M1.  It is
  not demonstrated.  A fix-reverted binary passes the original repro, all of
  `stress_xtable.sh`, and a read-then-write workload built to produce the state, so long as
  M1's same-leaf guard is present.  Recorded as unproven in §2.5; the fix is defensive.
- Changes: `evictCallback` refuses a protected slab; both `pEntry->pPage = pNew` sites now
  restore `locType` too; M1 gained a same-leaf guard (efficiency, not correctness); new
  `bench/stress_xtable.sh` + `gen_xtable.py`.
- **The new oracle does NOT catch this bug**, and both files say so in their headers.  It
  covers the cross-table shape, which the single-table generators structurally cannot reach.
  Shipping it as a regression test for the defect would have been a test that cannot fail.
- Files changed: `src/bf_cache.{c,h}`, `src/bf_btree.c`, `src/btree.c`, `src/bf_config.c`,
  `bench/stress_xtable.sh`, `bench/gen_xtable.py`, `BF_TREE_V2_PLAN.md`.
- Validation: `stress.sh` 54/54, `stress_buf.sh` 216/216, `BF_CACHE_SIZE=262144 stress_buf.sh`
  216/216, `stress_xtable.sh` 3/3 — all ALL CLEAN on the combined tree.
- Benchmark status: NOT RUN.  The M1 figures in its entry are counters, not throughput.
- Decisions: owner kept M1 after the re-rank; committed on an explicit instruction.
- Remaining blockers: **D2 needs an owner ruling** on the durability contract before anything
  can be built there.  D1's crash tests now also owe coverage of M1's flush point.
- Exact next action: **D1** — recovery/checkpoint ownership, the highest-ranked unblocked item.

### 2026-09-21 — Claude Opus 5 — D1 opened; crash recovery corrupts the B-tree

- Starting state: `main` at `c8e7046`, M1 and the `pEvictProtect` fix committed.
- Goal: D1, the highest-ranked unblocked item — prove or disprove the recovery/checkpoint path.
- Built `bench/recover_repro.sh`: SIGKILL after a committed transaction with
  `wal_autocheckpoint=0`, then three checkpoint orders (descend-first, checkpoint-first,
  checkpoint-in-a-separate-process), each gated on row count **and** `integrity_check`.
- **Finding: BF crash recovery leaves a structurally corrupt B-tree** —
  *"Tree 2 page 2 cell 24: Child page depth differs"*, in all three orders.  See D1 above for
  the three controls that make it ours and narrow it to the recovery path.
- The hole this probe was written for — the documented leaf→root `rootPgno` gap — turns out
  **not** to be the defect: no rows are lost in any order.  Worth recording, because that gap
  has been carried as "future work" since Phase 2 and the real problem was elsewhere.
- **A flaw in my own first version, worth keeping as a lesson**: it gated on row count only,
  printed `ALL CLEAN`, and displayed the corruption in passing.  A test that reports success
  while showing corruption is worse than no test.  Both halves gate now.
- Files changed: `bench/recover_repro.sh` (new), `BF_TREE_V2_PLAN.md`.
- Validation: the probe itself; stock control clean in all three; clean-close control clean.
- Benchmark status: NOT RUN.
- Exact next action: root-cause the corruption.  First moves: run the probe under a
  `SQLITE_DEBUG` build (the project's fastest diagnostic — the 2026-09-15 wal-index bug fired
  `walIndexAppend`'s own assert immediately); compare the base tree's page structure before the
  crash and after recovery; and check whether a crash with BF's insert buffering compiled out
  (`-DSQLITE_OMIT_BF_CACHE` is not enough — use the Phase-1 `bf_ro` shape) still corrupts,
  which separates the record-WAL from the flush path.

### 2026-09-22 — Zed GPT-5.6 — root-cause and fix crash-recovery tree corruption

- Starting revision/state: `wal-commit-frame-merge` at `b2292d3`; recovery trace preserved in
  `26a72a1`; untracked `tfg/` left untouched.
- Goal: reproduce, diagnose and fix the top-priority durability blocker in
  `BF_TREE_V2_RECOVERY_BUG.md`.
- Evidence gathered: reproduced all three failures at 250 and 2000 rows. The 250-row trace
  showed one recovered mini-page with `owner=5 root=5`, 49 genuinely absent records, and the
  transition from `rowid=245 leaf=5 depth=0 nPage=5` to
  `rowid=246 leaf=7 depth=1 nPage=7`. The committed WAL had correct `nTruncate=5` and page
  images 1–5. Thus duplicate replay and page-count mismatch were ruled out.
- Root cause: WAL v1 omitted the table root. Recovery defaulted `rootPgno` to the leaf owner,
  so checkpoint opened a write cursor on leaf 5 as a root. Its first split made page 5 an
  interior root over pages 6/7 while page 5 remained a child of the real root page 2.
- Changes made: bumped the BF payload to version 2; encoded/decoded/indexed `rootPgno`; logged
  each mini-page's owning root; restored it during cache replay; updated codec tests and the
  stale recovery-gap documentation.
- Files changed: `src/bf_wal.{c,h}`, `src/bf_btree.c`, `src/bf_cache.c`, `src/wal.c`,
  `src/pager.c`, `test/bf/wal_codec_test.c`, `BF_TREE_V2_RECOVERY_BUG.md`,
  `BF_TREE_V2_{KNOWLEDGE,PLAN}.md`, `CLAUDE.md`, `.claude/agents/esbmc-verifier.md`. `pager.c`
  only gained the missing forward declaration needed to compile the branch with `SQLITE_DEBUG`.
- Validation commands and exact outcomes: standalone `wal_codec_test`: `ALL PASS`; `make
  sqlite3`: success; `recover_repro.sh` at 250, 2000 and 4000 rows: all 3 scenarios pass at
  every size; `SQLITE_DEBUG` recovery at 250 rows: all 3 pass with no assertion; default
  `stress_buf.sh`: timed out at 10 minutes after at least 65 consecutive passes and no failure;
  `BF_CACHE_SIZE=262144 sh stress_buf.sh 1`: `ALL CLEAN` 12/12; `stress_xtable.sh`: `ALL
  CLEAN` 15/15.
- Benchmark status: NOT RUN; correctness-only change, no throughput number quotable.
- Decisions and rationale: persist the owning root in the physiological record instead of
  inferring it from mutable leaf identity or waiting for a query descent. File compatibility is
  intentionally not required, and a version bump makes old payloads fail closed.
- Remaining blockers or uncertainty: D1 still owes BF_FULL, multiple-root and crash-during-
  checkpoint coverage; D2's acknowledged-commit contract remains open.
- Exact next action: run the differential, small-ring and crash gates, then continue D1 edge
  coverage.

### 2026-09-24 — Claude Opus 5.5 — D1: a crash-differential oracle, and eight bugs it and a ROLLBACK generator found

- Starting state: `main` at `df84190`, clean except untracked `tfg/`.  All binaries on disk
  predated `df84190`'s merge or were built before it; rebuilt everything first (stale binaries
  have produced false findings here before).
- Goal: the previous entry's next action — gate the root-persistence fix, then D1 edge coverage
  (multiple roots, crash during checkpoint, `BF_FULL`).
- Built `bench/crash_oracle.py`: random 40–100-transaction workloads over four tables (one
  created mid-stream, one with a secondary index, overflow values, rolled-back transactions);
  stock hashes the logical state after every commit; BF is SIGKILLed after a random
  acknowledged commit and must recover to a committed prefix at or after it (minus the group
  window under `BF_GROUP`), pass `integrity_check`, and then reach stock's final state; four
  recovery orders including a SIGKILL *during* the checkpoint.  Verified to have teeth: the
  session-start binary fails 8/8 runs of the first two seeds.
- **It found, on its first run, that the BF load itself fails with "malformed" — no crash
  needed.**  Minimised to: committed buffered rows, then an empty `BEGIN;ROLLBACK`, then any
  read → the rows are gone, and gone for good after a clean close.  `sqlite3BtreeRollback`
  emptied the record cache, which since Phase 2 holds committed rows that exist only there and
  in the WAL.  Every ROLLBACK, including a failed COMMIT and an autocommit statement failing a
  constraint.  The four differential generators never issue a full ROLLBACK (only
  `ROLLBACK TO`), so this lived for the project's whole Phase 2.
- The complete list, with reproducers and fixes, is in D1 (bugs 1–8).  In brief: rollback
  destroyed committed rows (1, and 7 via a transaction-level `ROLLBACK TO`); recovery re-applied
  ops a flush had already put in base (2); recovery replayed torn commits (3); group commit tore
  transactions that also wrote pages (4); a torn tail starting with a record frame made the next
  write drop its own wal-index entry (5); reverse range seeks skipped buffered rows (6); an
  index-driven same-size UPDATE of a buffered row returned SQLITE_CORRUPT (8).  Each reproducer
  fails on the session-start binary and passes on the fixed one.
- Design decisions:
  * **Replay order is logged, not inferred.**  WAL payload v3 adds `BFWAL_OP_CLEAR`; a flush's
    commit logs one per flushed leaf ahead of its own records; replay starts each leaf after its
    last CLEAR.  My first design inferred supersession from page images (plus a per-leaf flush
    before in-place overwrites and at commit to keep that exact).  The oracles broke it twice —
    the per-leaf flush rebalanced dirty siblings (scan returned rows out of order), and even
    table-wide, a flush lands a leaf's records on whatever leaf holds their keys now, so a
    newer image of the *original* leaf may never exist.  With CLEAR, an op no CLEAR covers was
    never applied to base and no page-path write can have touched its key, so the extra flushes
    were removed again — which in turn exposed bug 8, which they had been masking.
  * **Rollback rebuilds the cache from the log** (WAL ops, then staged batches, then the open
    group batch) instead of emptying it.  The alternative — preserving committed records across
    a rollback in place — needs undo information the mini-pages do not keep.
  * These correctness mechanisms have counters but **no off switch**; §3.2 says why.
- Files changed: `src/{bf_btree.c, bf_cache.c, bf_cache.h, bf_config.c, bf_wal.c, bf_wal.h,
  btree.c, pager.c, pager.h, pcache.c, pcache.h, wal.c, wal.h}`, `test/bf/wal_codec_test.c`;
  new `bench/crash_oracle.py`, `bench/gen_rollback_stress.py` (fifth `stress_buf.sh` generator),
  `bench/torn_tail_repro.sh`; `bench/stress_buf.sh`, `bench/recover_repro.sh` (stale header);
  `BF_TREE_V2_PLAN.md`, `BF_TREE_V2_KNOWLEDGE.md`, `CLAUDE.md`.
- Validation, on the final source (amalgamation byte-identical to the one tested in scratch):
  `wal_codec_test` ALL PASS (new CLEAR cases); `torn_tail_repro.sh` PASS release and debug, and
  FAIL on both the session-start binary and a build with only the wal-index probe removed;
  `recover_repro.sh` 250/2000 rows and 250 under `SQLITE_DEBUG`: ALL CLEAN; `ckpt_repro.sh` OK;
  `stress_xtable.sh` ALL CLEAN 15/15; `gen_rollback_stress` sweep 0/72 diverged (12 seeds × 3
  journal modes × release+debug), and 0/32 with top-level savepoints added (session-start binary:
  17/32); crash oracle 612/612 across six configurations — default 160, `bf_cache_size=262144`
  120, `BF_GROUP=8` 160, `SQLITE_DEBUG` 32, `bf_promotion_rate=100` 80, 100-txn histories with
  ring + `BF_GROUP=4` 60.  `stress.sh` ALL CLEAN 54/54.  **At commit time (owner asked to
  commit before the gate finished) `stress_buf.sh` was at 65/65 passing, and its
  `BF_CACHE_SIZE`/`BF_GROUP=8`/`BF_PROMOTION=100` variants and `ring_repro.sh` had not run yet;**
  their results follow in the next entry.
- Benchmark status: NOT RUN.  Correctness-only change (§6.1).  Expected costs, all unmeasured:
  a write-transaction rollback replays the WAL's ops; each flush adds ~11 B of CLEAR per leaf
  to its commit; group commit no longer defers commits that write pages, so group-mode WAL
  savings on mixed workloads will shrink; `walFrames` reads a few wal-index slots per call.
- Remaining and owed: the `integrity_check`-inside-a-transaction false positive (D1, pre-existing,
  not fixed); a reproducer for `replay_dropped`>0 (`BF_FULL` during replay loses the record —
  the old comment claiming otherwise was false); a power-loss crash VFS (SIGKILL cannot test
  fsync ordering, which D2 needs); the checkpoint-architecture decision (D1, the user's).
- Exact next action: fold the top-level savepoint shape into `bench/gen_rollback_stress.py`
  (validated in scratch, above) once the gate releases `bench/`; then **commit, on the owner's
  go-ahead** — the change is uncommitted, and until it lands every ROLLBACK on `main` can lose
  committed rows.

### 2026-09-24 (cont.) — Claude Opus 5.5 — D2 settled: durable mode named, verified under power loss

- Starting state: branch `d1-rollback-replay-clear` at `d0f3904` (the D1 commit, made on the
  owner's instruction while the gate was still running; gate results below).
- Goal: D2 — what an acknowledged commit guarantees.
- Evidence: a survey of `../bf-tree` (D2 section): its committer waits until its record is
  `pwrite()`n in a ~1 ms shared batch, never fsyncs, and its WAL is off in every benchmark;
  its recovery is incomplete.  Tripwire WAL-volume measurements (NOT QUOTABLE) showed the
  whole group-mode saving is the deferral itself.
- **Owner decision (AskUserQuestion, 2026-09-24): "name it honestly".**  Implemented:
  `PRAGMA bf_deferred_commit` is the canonical name (`tool/mkpragmatab.tcl`), `bf_group_commit`
  kept as an alias; the comments that called the deferral "the paper-faithful setting"
  (`bf_config.c`, `bf_btree.c`) now say the opposite and state the N−1 window; §4.2 and
  `CLAUDE.md` amended.  No behaviour change.
- Validation: process-crash matrix `synchronous` {OFF, NORMAL, FULL} × mode {1, 8}, 288/288,
  loss only in deferred mode and within its window (D2 table).  Built the power-loss oracle
  (`bench/powerloss/plvfs.c`, `powerloss_oracle.py`); 285/285 across five configurations (D2
  table).  Oracle teeth: NORMAL loses acknowledged commits in every run, as it may.
  First-version oracle defect found and fixed: it took SQLite's WAL-header sync as covering
  commit 0.
- Benchmark status: NOT RUN.
- D1 gate on `d0f3904` (for the record the previous entry promised): see the next entry.
- Remaining: none of D2's boxes; drive write caches and directory fsync are out of the
  oracle's model.  §2.3's "~30× less WAL" is a deferred-durability number and must be
  labelled so wherever it is reported (harness report labels still owed).

### 2026-09-24 (cont.) — Claude Opus 5.5 — the gate in minutes, and three bugs the speed exposed

- Owner asked why the suite is slow.  Measured (above, §6.1b) and rebuilt: `bench/difftest.py`
  (parallel, tmpfs, binary snapshot, stock once per script) and `bench/gate.py` (every checker,
  two tiers).  Full gate: 50/50 tasks green in **~3.5 min**; quick tier **~50 s**.  The old
  scripts stay as the reference definitions; `recover_repro.sh`'s cleanup glob was narrowed so
  concurrent runs cannot delete each other's files.
- **Found by the first fast runs, all fixed:**
  1. *My own D1 regression* — rollback rehydration replayed the group-commit batch and then
     reset it, so a SECOND rollback before any commit lost deferred-committed rows
     (`bf_deferred_commit=8`, `gen_rollback_stress`).  Fixed with a carry list on the group
     (`struct BfGroup`): replayed by every rollback, staged ahead of the open batch, never
     consumed by a rollback; the deferral count is preserved so the N−1 window still holds.
  2. *Pre-existing lost update* — the write-through cache refresh returned early for a value
     too big for a mini-page (or refused), leaving the previously PROMOTED clean copy to serve
     the old value.  Now it drops the leaf's clean records (`nStaleCacheDrop`).  Repro: an
     index-driven UPDATE to an ~6 KB value after the row was read and promoted.
  3. *Nondeterministic promotion* (above) — which is why (2) survived: it needed a particular
     promotion pattern and appeared in ~22% of runs.
- `gen_rollback_stress` now also issues top-level `SAVEPOINT`s (bug D1-7's shape).
- Validation: full gate green on the final build (difftest 1,149/1,149; crash oracle 1,320
  runs; power-loss 240 runs; repros; codec; ring_repro).
- Benchmark status: NOT RUN.  Note for the campaign: promotion is now deterministic, so repeat
  runs of a benchmark cell are no longer independent draws of the promotion coin.

### 2026-09-24 (cont.) — Claude Opus 5.5 — H1b swept; the record hit rate was mis-measured

- Ran `configs/h1b.json` (54 runs, 0 failed) and `configs/h1b_seek.json`; results, table and
  verdict in the H1b item.  Copy-on-access: interior hit-rate optimum at 20–40, zero
  throughput gain; the engine matches a record-level simulation of its policy within ~1.5 pts.
- Found and fixed (`e153ea9`): the record hit rate counted lookups, not reads (a miss ~1.8x),
  understating every hit rate ever quoted by 10–15 points; new `seek_served`/`seek_leaf`
  counters, report.py switched.  And bfbench dropped stats rows past 40.
- Validation: quick gate green on `e153ea9` (12/12).  Numbers: within-campaign only.
- Exact next action: **D3-core** (let a buffered record shadow a same-key base cell), then D3a.

### 2026-09-29 — Claude Opus 5.5 — D3-core + D3a: existing-row UPDATE is buffered

- Committed first: H1b write-up (`f9c0e91`).
- D3-core turned out to be one hole, not a merge rewrite: shadowing already existed (write-back
  delete + re-insert) and the scans/flush/replay handled it; the point seek's exact-match exit
  did not.  Fixed (`btreeBfParkOnMini` + `sqlite3BfBtreeKeyDirtyOp`), and D3a widened the
  existing write-back-UPDATE block to base cells behind `SQLITE_BF_NO_UPDATE_BUFFER`.
- New generator `gen_update_stress.py`; a mutation test (shadow serve compiled out) fails
  109/162 cases, so the oracle can see the state it targets.
- Validation: full gate 50/50 on the final build; the `NO_UPDATE_BUFFER` build 648/648 on
  difftest base+ring; SIGKILL/recovery byte-identical to stock in two recovery orders.
- Numbers: tripwire only (above, NOT QUOTABLE).  Group 1 gains no bytes (one fixed-size frame
  per commit either way); the WAL-volume win needs group commit, as D2 says for inserts.
- Exact next action: the D-letter campaign (H6-style write arms: insert / update / mixed,
  group 1 and 32, `bf` vs a `NO_UPDATE_BUFFER` SUT), or D3b (blind insert) first if the owner
  prefers to batch the write mechanisms into one campaign.

### 2026-09-30 — Claude Opus 5.5 — D3b blind insert built; its generator found seven older bugs

- Owner: "build d3b first then benchmark".  D3b as designed in its item (REPLACE-shaped
  inserts skip `OP_NotExists`'s leaf read via a known-leaf bitmap).
- `bench/gen_blind_stress.py` exposed seven bugs that predate D3b (table in D3b); the two worst:
  every VACUUM of a table with buffered rows failed, and a ring free-list corruption segfault.
  Also learnt: a generator must be proven able to see its target (mutation test) -- the first
  version could not, until it used small pages; and a reducer's temp dir must be on tmpfs
  (rollback-journal fsyncs on btrfs-on-LUKS timed every run out, reading as "no divergence").
- Harness: `bfbench --insert-mode replace`, runner key `insert_mode`, SUTs `bf_noupd` /
  `bf_noblind` in `build_suts.sh --all`.
- Validation: full gate 50/50; mutation test (bitmap clears compiled out) 108/216 fail; crash
  test byte-identical to stock.
- Exact next action: the D-letter write campaign (`configs/d3.json`).

### 2026-09-30 (cont.) — Claude Opus 5.5 — D campaign: the write buffer cannot batch at this shape

- Ran `configs/d3.json` from clean `30c05a1` (44 runs, 85 min, 0 failed; a first attempt died
  at 9/44 in a shutdown and was discarded, not resumed).  v100 4M rows, 32 MiB budget, zipf 0.9,
  synchronous=NORMAL, WAL, harness default `wal_autocheckpoint` (SQLite's 1000 frames).
- **Mechanisms are live**: 61-68% of REPLACEs went blind; 350-430k buffered UPDATEs per cell;
  ablation SUTs show 0 for their counters.
- **No throughput win, and the reason is measured, not guessed**: `clear_logged` ~= ops in every
  insert/replace/update cell -- nearly every buffered record is materialised into its base leaf
  ALONE.  Between two auto-checkpoints (~1000 frames) ~1000 random records land on ~1000 of
  ~120k leaves, so each checkpoint flush reads and rewrites one leaf per record.  D3b's skipped
  leaf read is paid at flush time instead (replace read B/op: bf 5.8k vs bf_noblind 5.3k at
  group 1); D3a adds a record frame and still pays the page (update write B/op at group 1:
  bf 10.8k vs bf_noupd 7.7k; 0.92x vs 1.02x of stock).  Under UPDATE the ring also fills with
  dirty records (164k-378k evict stalls, 14-31% of updates fall back to base writes).
- Cells, ops/s vs stock (within-campaign; spreads in results/d3/RESULTS.md): insert bf 1.00 /
  0.73 (group 1/32, the 32 cell 68% spread); replace bf 1.01 / 0.98, noblind 1.00 / 1.17;
  update bf 0.92 / 0.97, noupd 1.02 / 1.02; mixed bf 0.87 / 0.88, noupd 0.91 / 0.95.  One real
  BF advantage: insert p99 latency 407 us vs stock 1018 us at group 1.
- Verdict: at this data:ring:checkpoint shape D3a/D3b MOVE work rather than remove it.  The
  lever is the checkpoint policy (the D1 checkpoint-architecture decision, owner's): records must
  live long enough to share a leaf when materialised.  Next measurement: an autocheckpoint axis
  (0 / 1000 / 10000 / 100000) on update and replace, bf vs ablation, reporting records per
  flushed leaf (ops / clear_logged) beside ops/s.

### 2026-09-30 (cont.) — Claude Opus 5.5 — M2 started as a measurement

- Owner: "let's work on m2", then chose *measure first* over a faithful port / unified pool /
  skip.  Reason recorded in the M2 item: a ring full page duplicates SQLite's pcache here.
- `runner.py` gains `ring_bytes` (explicit ring, pcache = rest of the same total);
  `configs/m2_split.json` (36 runs, ~2 h) launched from clean `aa1a49b`.
- The `d3_ckpt` campaign died with the previous session at 9/36 and was NOT restarted (it would
  have competed with M2 work); rerun it on an idle machine before the checkpoint decision.

### 2026-09-30 (cont.) — Claude Opus 5.5 — M2 answered by measurement: non-transfer as designed

- `results/m2_split_v2` (table in M2).  Records win per byte on scrambled zipf (+14% over stock
  at a 32 MiB ring); on contiguous zipf BF's I/O equals stock's at every split, so its 12-21%
  deficit is read-path CPU, which a ring full-page mirror cannot remove.  M2 as the reference
  designs it is recorded as a non-transfer in this fork (SQLite's pcache is the page arm).
- Proposed next, pending the owner: (a) profile the BF point-read path on zipf-raw at a 32 MiB
  ring (perf, per CLAUDE.md's loop) to find the CPU overhead; (b) make the harness default split
  ring-heavy (pcache sized to interior pages), since it dominates the current default.

### 2026-10-01 — Claude Opus 5.5 — H2: point-read path profiled; three accidents, one sort-order bug

- Owner: "go for it" on the M2 follow-up (profile first).  New item H2 holds the profile table.
- Fixed: recycled-page `memset` in `bfCacheFetch`, libc `memcmp` per 8-byte key compare,
  per-statement scratch malloc.  Smoke A/B (not quotable): 0.88x -> 0.925x of stock on
  zipf-raw point reads.
- Found and fixed: negative rowids sorted after positive ones inside every mini-page (wrong
  ORDER BY / range results with buffered negatives).  Sign-flipped encoding, WAL payload v4,
  merge generator extended and mutation-checked (HEAD 180/216, fix 216/216).
- Gate: quick 12/12, full 50/50 (difftest 1581/1581).  All SUTs rebuilt from this tree.
- Still pending: rerun `d3_ckpt`; the H2 open boxes (preview prefix, redundant probes).

### 2026-10-01 (cont.) — Claude Opus 5.5 — H2 probe memo built; no gain; re-profile names the key load

- `86229da` committed (H2 accidents + negative-rowid fix), owner's go-ahead.
- Probe memo built per owner ("go for the repeated lookups"): correct, fires on every leaf
  seek, gate green, +0.4% (noise).  Its guard is oracle-blind (mutant 720/720).  I recommended
  dropping it; owner: "keep it and commit".
- Re-profile: the remaining gap is the key-byte cache miss in `bfBinarySearch` -- the preview
  port (fence prefix) is the evidence-backed next step.


### 2026-10-01 (cont.) — Claude Opus 5.5 — probe memo committed; H7 direct-I/O VFS queued next

- Owner kept the probe memo: committed `5a04bdb` after the full gate (50/50, difftest 1581/1581).
- Correction (rule 11, append): the two entries above call the point-read item "H2"; that ID
  was already the paper-shape warmup milestone.  The item is now **P1**.
- Owner: set up a direct-I/O test through a VFS so the gains from avoided disk reads can be
  measured reliably, after the test suite.  Added as **H7**, ranked first in §5's order.
  Pending behind it: P1's preview port, the `d3_ckpt` rerun.

### 2026-10-01 (cont.) — Claude Opus 5.5 — H7 built and measured: the read win appears under direct I/O

- `ea90ee3`: bfdio O_DIRECT shim in bfbench, per-run mincore proof, `dio_smoke` + `dio` configs.
- `results/dio` 48/48, all direct runs proven: scrambled point reads **1.49x** stock at a 32 MiB
  ring under direct I/O (1.12x buffered); contiguous point reads and scans get WORSE as the
  ring grows (0.79x / 0.60x at 32+4) because pages beat records per byte when hot keys cluster.
- Consequences (owner to rank): reopen **M2** (unified page+record pool) on this evidence;
  **M3** (scan promotion) is now a measured cost; P1's preview port is CPU-side and matters
  less where misses dominate.  Still pending: `d3_ckpt` rerun.

### 2026-10-03 — Claude Opus 5.5 — M2 built and gated; two older engine bugs found on the way

- **M2 full pages** (design + drop-point table in the M2 item): `src/bf_cache.{c,h}`,
  `bf_btree.c`, `pager.c`, `bf_config.c`; switch `SQLITE_BF_NO_FULL_PAGE`, SUT `bf_nofull`.
  New oracle `gen_fullpage_stress` (difftest + `stress_buf.sh`) and `fullpage_reset_repro.sh`
  (gate `repro:fullpage_reset`).  Mutation-checked: removing the `pager_write` drop fails 29-32
  of 54 runs per variant; removing the truncate drop fails the reset repro.  Movepage/ForgetPage
  drops are provably unreachable/redundant today (see the table).
- **Bug 1, pre-existing (use-after-free):** `sqlite3PagerSetPagesize` replaces the pcache2
  instance, which a BF pager borrows as its `pBfCache` (`bBfCacheShared`), leaving the pager on
  freed memory.  Reached by VACUUM of a database whose page size is not the default (it attaches a
  fresh db, then `BtreeSetPageSize`).  Was latent -- the freed block happened not to be reused --
  until M2's allocations made `gen_blind_stress` segfault.  Fix: re-bind after the swap.
- **Bug 2, pre-existing (committed-row loss):** rollback rehydrate's replay had no fallback
  for `BF_FULL`; `sqlite3BfRecordWrite` reclaims with ONE 16-slab sweep, and right after
  ClearCache the FIFO head is small orphans, so a ~1.4 KB committed record was dropped
  (`replay_dropped` 0->1; `gen_update_stress` seed 11, ring variant, WAL).  Fix: replay keeps
  sweeping until the write fits or the sweep stops progressing.  Residual: a DIRTY head still
  blocks the sweep, and then a record is still dropped -- counted in `replay_dropped`.
- Also: zero-length `memcpy(…, NULL, 0)` in `sqlite3BfMiniPageInsert` (UBSan), guarded.  The
  whole buf oracle ran under ASan+UBSan, all 4 variants: clean after these fixes.
- S1 note added: two connections writing one file diverge from stock with or without M2.
- `gate.py --full` GREEN 51/51 (difftest 1797/1797); quick gate re-run after the repro's path
  fix GREEN 13/13.  Committed `2698253`.  Next: the M2 campaign (M2 item checkbox).

### 2026-10-05 — Claude Opus 5.5 — M2 letter-gate campaign started

- `e61864f`: `configs/m2.json` (= `dio.json` arms, budget, splits and op-count warmup, with
  `bf_nofull` beside `bf`; 84 runs, `--shuffle 7`, ~3 h) + `m2_smoke.json`; `report.py` gains
  `full creates / full reads/op / full evict` columns.  SUTs rebuilt from a clean tree (the
  `bin/` set predated M2).
- `m2_smoke` (direct I/O, 32 MiB ring, NOT quotable): scrambled zipf 0 full pages (stays
  records, as designed); zipf-raw 226 creates, 0.055 full-page reads/op; 32-row scans 3391
  creates, 0.29 reads/op, and bf 7.1k vs bf_nofull 5.4k vs stock 9.5k ops/s.
- `results/m2` done (84/84, 209 min).  Throughput unquotable (device latency stepped ~72 -> ~135
  us/read at run 39; CPU/op drifted); device reads/op are deterministic and answer the question:
  full pages cost scrambled reads nothing, cut scan device reads 23% at a 32 MiB ring, and
  clustered point reads only 5%; BF stays above stock on both clustered arms (1.21x / 1.35x
  reads).  Detail in the M2 item.  Next candidate: M3 (scan promotion), owner to rank.

### 2026-10-05 (cont.) — Claude Opus 5.5 — M3 built: scans promote pages, not records

- `89ccce2`: per-leaf scan promotion (`PRAGMA bf_scan_promotion`, default 30), faithful to
  `range_scan.rs`; design, counters, ablation and oracle coverage in the M3 item.  Gate `--full`
  GREEN 51/51.  `results/m3` done: scans -10.5% device reads / +11% ops vs bf_noscan at 32M;
  a 90/10 scrambled mix is best with `bf_scan_promotion=0` (1.17x stock, -19% device reads),
  where the default 30 lets scan full pages displace hot records.  Default = owner decision.

### 2026-10-05 (cont.) — Claude Opus 5.5 — M4 built; campaign stopped at 21/24; D4 prepared

- `a23720e`: M4 eviction batching (`bf_evict_target`, default 1024), gate GREEN.  `results/m4`
  (owner stopped it at 21/24): neutral on scrambled reads; +9% device reads on clustered point
  reads and +4% on scans vs the pre-M4 sweep, mechanism unexplained -- see the M4 item.
- `configs/d4.json` written (64 B write-amp re-measure: insert, v32/v64/v100/v200, bf vs stock,
  autocheckpoint 0, group 1); NOT run -- the owner stopped it before it started.

### 2026-10-05 (cont.) — Claude Opus 5.5 — profiling + telemetry: a harness bug and M4's mechanism

- `24d7ada`: perf on the scan arm showed 43.6% of CPU in `sqlite3Reprepare` -- bfbench re-bound
  `LIMIT ?` per scan, which expires the statement (SQLite varmask).  Fixed; stock scans 9.2k ->
  11.4k ops/s.  Every scan THROUGHPUT ratio from H7/M2/M3/M4 was compressed toward 1; device
  reads/op are unaffected.  New `bench/tools/profile_arm.py` replays a campaign cell under perf.
- Copy-on-access telemetry explained M4's regression (second-chance copies starved by a
  just-full ring) and `bfCoaAlloc` fixes it -- see the M4 item, point 5.
- Residual scan CPU: `sqlite3BfBtreeRecordExists` still runs per scan row (3.8% self) though
  scan rows no longer promote records -- small, open.
- Design note raised by the owner: the fork runs a full page store beside the ring (two
  caches, split budget, leaves cached twice), where the reference has ONE pool.  To be
  discussed before further tuning of the split design.

### 2026-10-05 (cont.) — Claude Opus 5.5 — the unified pool: BF matches or beats stock on every arm

- Owner question: why two caches?  The fork registered as SQLite's pcache2 but kept a whole-page
  store BESIDE the ring (split budget, leaves cached twice); ../bf-tree has ONE pool -- inner
  nodes heap-allocated, always resident, outside the budget (`inner_node.rs`); a leaf is cached
  only in the circular buffer, a base leaf is read into a per-op `tmp_buffer` and dropped
  (`mini_page_op.rs:257`).  Owner decisions: interior pages do NOT count against the budget;
  leaves kept only while pinned (exactly the reference); full-page triggers unchanged for now.
- `44c108c` `PRAGMA bf_unified_pool` (default OFF): `bfCacheUnpin` drops a known table leaf
  (leaf bitmap, now kept in every write-buffering build) when SQLite releases it; page 1 and
  interior pages are retained off the LRU, outside `nMax`/`xPagecount`.  Gate GREEN 51/51;
  oracle with the pool on 1296/1296 (scratch variants uni / uni_ring / uni_p100); crash 36/36.
  Harness: runner `unified_pool` (ring = whole budget, 16-page store), `bfbench --unified-pool`.
- **`results/unified`** (24/24, 60 min, `--shuffle 7`, direct I/O, 32 MiB budget, every run
  proven, device wait 72-76 us throughout, repeats within 1%).  Device reads/op (ops/s):

  | arm | stock | split ring 4M | split ring 16M | **unified** |
  |---|---|---|---|---|
  | point, scrambled zipf | 0.657 (14.6k) | 0.583 (16.1k) | 0.494 (18.6k) | **0.435 (21.1k) = 1.45x** |
  | point, contiguous zipf | 0.389 (24.0k) | 0.403 (22.6k) | 0.415 (22.2k) | **0.385 (23.7k) = 0.99x** |
  | 32-row scans | 0.724 (11.6k) | 0.754 (10.7k) | 0.793 (10.3k) | **0.728 (11.1k) = 0.96x** |

  1. **First configuration in the project's history that is at or below stock's device reads on
     all three arms**, and the best BF configuration on every arm.  The clustered-read and scan
     reversal H7 found is gone: full pages now serve 0.575 (zipf-raw) and 1.06 (scans) leaf
     reads per op.
  2. Scrambled point reads: 34% fewer device reads than stock, 1.45x throughput -- above the
     best split (+13%), because the ring now has the whole budget (cached 158k vs 81k).
  3. Residual: scans 0.96x ops at equal reads = CPU (35.3 vs 32.6 us/op; ring memcpy per leaf
     + `RecordExists` per row); clustered 0.99x.
  4. **Caveat that travels with these numbers:** page 1 + 310 interior pages (~1.2 MiB, 3.8% of
     the budget) are resident outside BF's budget, per the owner's decision and the reference's
     model; stock's 32 MiB includes its interior pages.
- Next (owner): make unified the default?  Then the experiments decision 3 deferred (full-page
  triggers), the buffered-I/O arm, and the scan throughput re-measure (`24d7ada`).

### 2026-10-06 — Claude Opus 5.5 — the unified pool is the only design

- Owner: "it should be the only option -- this is the correct design".  `PRAGMA bf_unified_pool`
  removed; `bfCacheUnpin` always drops known table leaves and retains page 1 + interior pages
  outside the budget.  The runner's split knobs (`ring_bytes`, `bf_page_cache_floor`,
  `bf_ring_round`) now REFUSE to run; the budget must be a power of two (ring = budget).
  Every pre-2026-10-06 config with a 36M budget or a ring_bytes axis is historical.
- Leaf identification needs the leaf bitmap, which exists only in write-buffering builds:
  `bf_ro` (no SQLITE_BF_INSERT_BUFFERING) keeps leaves on a 16-page LRU and is no longer a
  meaningful SUT.
- Gate `--full` GREEN 51/51 with the pool as default (difftest 1797/1797); quick gate re-run
  after the bf_ro compile guard GREEN 13/13.  All ablation variants compile.
- Parity matrix (§3.3) updated: full pages (read side), scan promotion, eviction batching done.

### 2026-10-06 (cont.) — Claude Opus 5.5 — item 3: merge-on-eviction for dirty mini-pages

- Reference: `eviction_callback` (`tree.rs:1543-1602`) merges a dirty mini-page into its base leaf
  (`try_merge_mini_page`) -- eviction never refuses.  Ours refused and stopped the sweep; M1's
  relief merged from the INSERT path only, by flushing the stalled leaf's whole TABLE.
- Probe first (`results/dirty_probe`, unified pool, direct I/O, 32 MiB, 1 run each; new gauges
  `alloc_fails`, `dirty_list_pages`): update=100 -> 24,101 stalled sweeps, 24,053 allocations
  with no room, 9,141 update fallbacks (6.3%), 0 relief -- buffered UPDATEs (D3) never reached
  it.  Inserts: 71 stalls.  Read/update mixes never filled the ring within the run.
- Change: `sqlite3BfBtreeRelieveEvictStall` merges ONE stalled leaf (`bfFlushOneMiniPage`), as the
  reference does, re-sweeps, and merges the next dirty head, up to `BF_EVICT_MERGE_MAX` = 16;
  the UPDATE refusal path now calls it (merge, re-seek, retry once) like inserts.
  Switch unchanged: `SQLITE_BF_NO_DIRTY_EVICT`.
- `results/dirty_probe2`: update=100 stalls 24,101 -> 286, alloc fails 24,053 -> 227, update
  fallbacks 9,141 -> 63; 68 leaves merged, 63 retries succeeded; page frames/commit unchanged
  (0.86).  Inserts unaffected (44 stalls).  ops/s not quotable (single unpaired runs; both arms
  moved, the untouched insert arm included).
- Open: read-only transactions cannot merge (needs a write txn); whether reads meet a dirty head
  in practice is unmeasured -- the mixes never filled the ring.  Gate `--full` GREEN 51/51.

### 2026-10-06 (cont.) — Claude Opus 5.5 — item 4: four smaller reference mismatches, and a merge-scan bug they exposed

- Against `../bf-tree`, each with its ablation:
  a. **Upgrade shed ON by default** (`mini_page_op.rs:744` copies with `discard_cold_cache=true`);
     `SQLITE_BF_NO_UPGRADE_SHED` (SUT `bf_noshed`, replaces opt-in `bf_shed`).
  b. **REF on the lower-bound candidate** before the equality test (`leaf_node.rs:1655-1659`), so
     a mini-page miss marks the record it landed on; `SQLITE_BF_NO_LOWER_BOUND_REF`.
  c. **Copy-on-access for dirty mini-pages and on the write path** (`move_cache_page_to_tail`
     copies whatever the page holds; `tree.rs:992-995` after every insert into a cached page);
     `SQLITE_BF_NO_DIRTY_COA`.  Also keeps hot dirty leaves off the head (item 3).
  e. **`bf_min_record` default 4** (`config.rs:27`; their benchmark never overrides it).  Our
     ladder and pragma silently clamped anything < 8, so 4 was impossible; floor now 2 like the
     reference (`config.rs:430`).
  d. NOT changed, flagged for the owner: the reference never caches a NEGATIVE lookup on read
     (`tree.rs:1410-1413` promotes only `Found`); our phantoms are a fork extension, not a gap.
- **Bug exposed (pre-existing assumption):** the merge scan resumed from a raw index (`bfIx`)
  into the dirty mini-page and assumed the page "stable across steps" (`btree.c` bfMergePick
  comment) -- only the scanning cursor's own promotion was suppressed.  (a) and (c) can now
  SHED records from a dirty page between steps, shifting the array: gate `--full` RED,
  `buf/ring gen_fullpage_stress s5`, a scan returned a row's pre-UPDATE value (final dump
  correct).  Fix: the position is a KEY BOUND (`bfIxBound`/`bfIxBoundLeaf`; forward = first insert
  with rowid >= bound, reverse = last <= bound), re-found by binary search in the merge
  primitives; consume sites advance it.  Mutant with the bound disabled diverges again.
- Gate `--full` GREEN 51/51.  UNMEASURED: (a)/(c)/(e) change capacity and retention; they need
  the next campaign (with the ablations) before any number is quoted.

### 2026-10-07 — Claude Opus 5.5 — `results/parity34`: items 3+4 measured with their ablations

- Config `configs/parity34.json` (`0943777`): unified pool, direct I/O, 32 MiB, v100 4M rows,
  2 repeats, shuffle 7, 60/60 runs clean, manifest not dirty.  SUTs: stock, bf (all on),
  bf_noshed (4a off), bf_nodirtycoa (4c off), bf_nolbref (4b off), bf min_record=64 (4e off).
  Quoted metric: device reads/op (repeat pairs agree to <=0.5%); ops/s pairs spread up to 25%
  -> NOT quotable.
- Device reads/op, and each switch-off vs bf (negative = turning it off reads LESS):

  | arm | stock | bf | noshed | nodirtycoa | nolbref | min_record 64 |
  |---|---|---|---|---|---|---|
  | point zipf (scrambled) | 0.657 | **0.454** (1.45x) | -1.3% | 0.0% | +1.4% | -2.7% |
  | point zipf-raw (clustered) | 0.389 | **0.368** (1.06x) | -2.1% | -0.2% | +4.9% | +5.0% |
  | scan zipf-raw | 0.723 | 0.728 | 0 | 0 | 0 | 0 |
  | update | **0.657** | 1.865 (2.84x MORE) | -0.1% | 0.0% | -0.2% | -0.3% |
  | insert | **1.182** | 2.228 (1.89x MORE) | +0.3% | 0.0% | 0.0% | 0.0% |

- Item 4 per change: (b) lower-bound REF is the one clear win (+4.9% reads without it on
  clustered, +1.4% scrambled).  (a) shed costs 1.3-2.1% reads on point arms (keeps 9-10% fewer
  records); the reference does it, kept for parity, an experiment candidate.  (e) min_record 4 is
  workload-split (+5% better clustered, 2.7% worse scrambled) -- consistent with
  [[size-class-base-must-be-tuned]].  (c) no effect on reads; on updates it is what holds the
  stalls down: with it off, 405 stalls / 309 alloc fails / 110 update fallbacks; with it on 0.
- Item 3: with item 4c on, update=100 runs with ZERO stalls (`results/dirty_probe` 24,101 before
  item 3).  The relief itself ran 118 merges in the nodirtycoa arm and every retry succeeded.
- **NEW FINDING, outside items 3/4 -- the write arms read 2-3x more than stock, every SUT alike.**
  Decomposition per op (bf, update): 1.00 buffered record, 1.00 record frame, **0.87 merges,
  0.86 page frames**, 1.86 device reads; insert: 1.00 merges, 1.36 page frames, 2.23 reads.
  So each buffered record is merged into its base leaf ALONE: the mini-page is evicted holding
  ~1 record, the merge re-reads the leaf (~0.9-1.0 reads/op) on top of the read the UPDATE /
  uniqueness probe already paid (~1.0, vs stock 0.66 because the unified pool keeps no leaf
  after unpin), and writes a page frame anyway -- the record WAL buys nothing.  Same shape as
  the D3 checkpoint finding (~1 record/leaf).  Next: profile this arm (where the merge is
  triggered, how many records a merged page held), and compare with the reference's write
  path before any change.

### 2026-10-07 (cont.) — Claude Opus 5.5 — write-arm diagnosis: two causes, both measured

Profile (`profile_arm.py`, parity34 cell 30, bf update=100) + replays of the same cell:
- **Cause 1 -- checkpoint materialisation (~0.9 of the 1.86 reads/op).**  33% of all samples sit
  under `sqlite3WalDefaultHook -> sqlite3Checkpoint -> bfCheckpointMaterialize ->
  sqlite3BfBtreeFlushAllDirty -> bfFlushOneMiniPage`: the default `wal_autocheckpoint` (1000
  frames) merges EVERY dirty mini-page into its leaf; under scrambled zipf over ~110k leaves that
  is ~1 record per leaf, each costing a leaf read + a page frame.  Eviction merges do NOT cause it
  (evict_stall_seen = 0 with item 4c).  NB `merges` counts RECORDS applied
  (`nMergeToBase += nApplied`), not flushes.  Replays: autocheckpoint 0 -> 0.93 reads/op;
  10000 -> 1.71 (records/leaf grows only slowly with the interval).
  **Reference:** its CPR snapshot (`snapshot.rs:913`, `snapshot_mini_page`) writes dirty
  mini-pages AS mini-pages to the snapshot file; it never merges them to base to truncate a
  log.  Ours must, because SQLite resets the WAL from frame 1: a record not in base has no
  other durable home.  Carrying records into the next generation is not crash-safe as is --
  the first new frame (new salt) invalidates every old frame, so a crash before the carry
  commit is durable loses committed records; no write ordering inside one WAL file avoids it.
  Options for the owner (none started): (a) decouple record materialisation from page
  backfill (materialise every K checkpoints / at a WAL-size bound; costs WAL growth);
  (b) a carry protocol that needs a second durable location = the sidecar the locked design
  forbids; (c) accept and report it as the SQL/WAL structural cost.
  Measurement caveat: the bfdio shim covers the MAIN DB only; the WAL is buffered I/O, so with
  autocheckpoint 0 stock re-reads its pages from the WAL through the OS cache (0.011 reads/op)
  and the arm is not comparable.  Compare write arms at the default autocheckpoint only.
- **Cause 2 -- the UPDATE's own row read (~0.9-1.0 reads/op vs stock 0.66).**  SQL UPDATE
  seeks with a WRITE cursor and `sqlite3BfBtreeDescentServe` refuses write cursors
  (`BTCF_WriteFlag`), and serves only CLEAN `BFOP_CACHE` records, so every update reads its
  leaf even when the row is cached; the unified pool keeps no leaf after unpin, while stock's
  page cache does.  The reference's update is a blind upsert that reads nothing.  Candidate
  (unbuilt): let a write cursor be served from the mini-page (clean or dirty INSERT record)
  when the following op is a buffered update -- needs D3's buffered-update path to accept a
  leaf-less (BTCF_BfLeaf) cursor.  Same question for insert's uniqueness probe (a cached
  phantom answers it).
- Owner priority 2026-10-07: READ performance first; both write items parked behind it.

### 2026-10-07 (cont.) — Claude Opus 5.5 — read audit at parity; M5 mini-page cap (`505347d`)

- Read-path re-audit against `../bf-tree` (owner: reads are the priority).  Point reads:
  promote a record on a base-page read at `read_promotion_rate` (`tree.rs:1408-1440`,
  `read_record_cache` default true -- full pages are NOT a read-miss mode by default); a hit
  in a mini-page/full page gets copy-on-access (`tree.rs:1384-1392`).  Ours matches.  Every
  miss in `results/parity34` costs exactly one device read (455,270 misses = 455,270 reads,
  scrambled arm), and the scrambled hit rate (54.6%) is near the Zipf(0.9) ideal for the
  132k records the ring holds (~63%).  Bytes/record (242 B for ~110 B rows, mini-pages
  averaging 445 B = the 2-record class) is the reference's own ladder, not a fork defect.
- **Gap found: the mini-page cap.**  The reference derives `max_mini_page_size` (`tree.rs:
  204-210`) = 2048 B for a 4 KiB leaf with its defaults, adds it as a class, and never grows a
  mini-page past it (`leaf_node.rs:1713` searches all classes except the leaf size); beyond
  it the page merges and becomes a FULL page (`mini_page_op.rs:771, 938-956`), for read
  promotions too.  The 2026-09-21 audit was right that the 2048 constant is deprecated, but
  the derived value is the same 2048.  Ours grew 1600 -> 4096: a mini-page as large as the
  page it caches part of, and a hot leaf went full only past 4096.  Expected to matter most
  on clustered reads, where `results/parity34` shows 19.6 MB of mini-pages serving 2% of
  lookups while ~550 full pages serve 61%.
- **M5 (`505347d`)**: ladder 64 128 256 448 832 1600 **2048** 4096 (identical to the
  reference's), growth capped at `BF_MAX_MINI_GROW`; clean -> full page at the cap, dirty ->
  compaction/merge path; `bfDirtyRecordFits` refuses records that cannot fit a capped page.
  Counter `mini_cap_hits`; ablation `SQLITE_BF_NO_MINI_CAP` (SUT `bf_nocap`, old ladder
  byte-for-byte).  Smoke: 20k rows x 60 B, cold cache, promotion 100 -> 34 cap hits -> 34 full
  pages.  Gate `--full` GREEN 51/51 (twice).  Campaign `configs/m5.json` queued behind
  `configs/paper_small.json` (reads at the paper's ~32 B record shape, pre-M5 binaries).

### 2026-10-08 — Claude Opus 5.5 — `results/paper_small`: reads at the paper's record shape (pre-M5)

- `configs/paper_small.json`: 20M rows x 16 B values (526 MB db), direct I/O, unified pool,
  budgets 32/128 MiB, 2 repeats, 16/16 clean.  Binaries from `0943777` (pre-M5).
  Device reads/op (stock / bf):

  | arm | 32 MiB | 128 MiB (ring NOT full: evictions 0) |
  |---|---|---|
  | scrambled zipf | 0.724 / **0.473** (1.53x fewer) | 0.518 / **0.360** (1.44x) |
  | raw zipf (the paper's) | **0.391** / 0.404 (+3%) | **0.220** / 0.306 (+39%) |

- Small records do NOT widen the scrambled win (1.53x vs 1.45x at 100 B): 57-69 B/cached
  record at ~4 records per mini-page.  The 128 MiB cells never filled the ring (12M warmup
  ops; ~62 MB used) -- mid-fill, not steady state; do not quote them as such.
- **Raw zipf loses.**  bf 128 MiB: 122k mini-pages (~57 MB) serve 2.9% of lookups; 1,126 full
  pages (~4.6 MB) serve 67%.  With contiguous hot keys the reuse is SPATIAL (other keys of a
  warm leaf), so a promoted single record is rarely re-read; a page cache exploits it, a
  record cache does not.  The reference mitigates this only through the mini-page cap
  (warm leaves turn full once their mini-page outgrows it) -- which we lacked until M5, and
  at 16 B records a 4096 B mini-page meant ~120 records before going full vs ~60 at 2048.
  Queued: `configs/paper_small_m5.json` (32 MiB, stock / bf / bf_nocap), behind `m5.json`.

### 2026-10-08 (cont.) — Claude Opus 5.5 — `results/m5` measured; B3b read mode built (`9332035`)

- `results/m5` (30/30 clean, bins `0a67b84`): device reads/op, bf (cap) vs bf_nocap:
  scrambled 0.4537 vs 0.4536 (0.0%); **clustered 0.3831 vs 0.3687 (+3.9% worse)**; scans,
  update, insert 0.0%.  mini_cap_hits 588 = full_page_creates 588 on clustered.
- **Correction to the M5 entry above.**  Pre-M5, a CLEAN mini-page did not grow to 4096: the
  1600 -> 4096 step returned BF_WANT_FULL (`newSize >= szPage`), so clean leaves already went
  full past 1600 B (nocap: 621 full creates with 0 cap hits).  Only DIRTY pages could reach
  4096.  M5 therefore lets clean pages grow to 2048 before going full -- later, not sooner --
  which is what costs the 3.9%.  Kept: it is the reference's ladder byte for byte (owner rule:
  parity first, then experiment).  "Go full earlier" is an experiment-phase lever.
- **B3b (`9332035`)**: `PRAGMA bf_read_record_cache` = the reference's `read_record_cache`
  (default 1).  0 = a promoted read miss caches the whole leaf instead of the record
  (`tree.rs:1457`), clean leaves only.  bfbench `--read-record-cache`, runner key
  `read_record_cache`, opt-in difftest variant `readfull` (NOT in the default gate; 168/168
  clean; one case created 241 full pages over a cycling ring).  Gate `--full` GREEN 51/51.
  Campaign `configs/b3b.json` queued (v100 + v16, scrambled + raw, 32 MiB, stock / bf / bf
  mode 0).
- `results/paper_small_m5` (12/12, 32 MiB, v16): scrambled stock 0.724 / bf 0.473 / nocap 0.473
  (cap inert, 1.53x); **raw stock 0.391 / bf 0.428 / nocap 0.405** -- the cap costs 5.9% (261 vs
  381 leaves went full) and leaves bf 9.6% behind stock.  Same direction as `results/m5`.
- `results/b3b` (24/24, bins `6a46013`, 32 MiB, direct I/O): device reads/op, x = stock/bf.

  | arm | stock | bf record mode (default) | bf page mode (`read_record_cache=0`) |
  |---|---|---|---|
  | v100 scrambled | 0.657 | **0.454 (1.45x)** | 0.658 (1.00x) |
  | v100 raw | 0.389 | 0.383 (1.01x) | 0.392 (0.99x) |
  | v16 scrambled | 0.724 | **0.473 (1.53x)** | 0.723 (1.00x) |
  | v16 raw | 0.391 | 0.429 (0.91x) | 0.393 (1.00x) |

  Page mode is a FIFO page cache and lands on stock's LRU everywhere (each promoted leaf is
  evicted again: ~145k creates / ~145k full evictions).  Record mode is the whole win, and only
  where hot records are SCATTERED; with contiguous hot keys the best either reference mode does
  is parity, and record mode at small records loses 9% (mini-pages hold 365k records serving
  3.5% of lookups, memory a page cache would have used).  **Reads are at parity of mechanism
  with the reference in both modes.**  Anything beyond -- e.g. adaptive admission (record vs
  leaf per leaf, by observed spatial reuse), going full sooner than the cap -- is
  experiment-phase and needs the owner.

### 2026-10-08 (cont.) — Claude Opus 5.5 — experiment phase, X1: adaptive record-vs-leaf admission

- Owner "go ahead" after the read audit -> experiment phase on reads (the write-path options
  stay with the owner: they change the durability design).
- **X1 (`fefab82`, `085e5b6`; default OFF -- not in the reference)**: per-leaf tallies of
  descent-shortcut lookups that find the leaf's mini-page and hit / miss the key, kept in
  `BfMapEntry`'s three padding bytes (hit, miss, epoch; entry size unchanged; reset on
  ForgetPage), aged into rates (global epoch every 65,536 tallies; counts halve per elapsed
  epoch).  `PRAGMA bf_adaptive_full=N`: a read promotion on a clean leaf whose mini-page
  has >= N recent misses and misses >= 4x hits caches the whole leaf instead of the record --
  spatial reuse is what a page serves and a record cache cannot.  Counter `adaptive_full`;
  opt-in difftest variant `adaptive` (168/168); gate GREEN.
- Replay probes (single runs, NOT quotable), v16 32 MiB, device reads/op:
  unaged N=8: raw 0.430 -> 0.328, scrambled 0.473 -> **0.615** (every leaf eventually crossed);
  aged N=8: raw **0.317** (stock 0.391, record 0.428), scrambled **0.473** (unchanged);
  aged N=4: raw 0.323, scrambled 0.489.
- Campaign `configs/x1.json` running: stock / bf / bf N=8 / bf N=16, v100 + v16, raw + scrambled.
- `results/x1` STOPPED by the owner at 18/32 runs (v100 arms complete, v16 partial).  Device
  reads/op (2 repeats unless noted; x = stock/that):

  | arm | stock | bf record mode | X1 N=8 | X1 N=16 |
  |---|---|---|---|---|
  | v100 scrambled | 0.657 | 0.454 (1.45x) | 0.454 (1.45x) | 0.454 (1.45x) |
  | v100 raw | 0.389 | 0.383 (1.02x) | **0.333 (1.17x)** | 0.372 (1.05x) |
  | v16 raw (1 run each) | 0.392 | -- | **0.317 (1.23x)** | -- |

  X1 at N=8 keeps the scrambled win intact and turns raw from parity into a win; N=16 admits
  too few leaves.  Missing: v16 scrambled (replay probe: 0.473 at N=8 = record mode) and the
  rest of v16 raw.  X1 stays DEFAULT OFF pending the owner.

### 2026-10-12 — Claude Opus 5.5 — concurrency model decided; multi-connection correctness (`61602bf`)

- **Owner decision**: one writer + N readers, ONE record cache PER CONNECTION (duplicated, as
  stock duplicates its page cache); no shared cache (S1a dropped); never modify stock to fit
  BF.  Then: correctness debts before the heavy (VPS) campaign.
- New oracle **`bench/mconn_oracle.c`**: one writer + K reader connections in one process
  (separate pagers), seeded interleaving of writer txns (insert/update/delete, commit/rollback,
  PASSIVE/RESTART checkpoints) and reader txns; every read (point, range ASC/DESC, count) is
  checked against an in-process model of the snapshot that reader must see (taken at its
  first read in the txn); fails on any `replay_dropped`.  Passes on stock first.  NOT in the
  gate yet (owner protects gate time) -- run by hand, see its header.
- It found three bugs the single-connection gate cannot see:
  1. **Committed buffered rows invisible to other connections.**  `pBfWal` was filled only by
     a connection's own recovery scan / own writes.  Fix `sqlite3WalBfCatchUp`: ingest
     (iBfIngested, mxFrame] per WAL generation (salt).
  2. **Reader record cache survived another connection's commit** (`pager_reset` never drops
     mini-pages): stale clean records, replays stacked on old replays (merge scan emitted keys
     twice).  Fix: `btreeBeginTrans` rebuilds the cache (`sqlite3BfBtreeSnapshotRehydrate`,
     the rollback rehydrate) when the WAL snapshot (mxFrame, salts) differs from the one it
     reflects (set at own commit).  First attempt keyed on the pager data version, which also
     moves on OWN commits/checkpoints: spurious rebuilds dropped records in a 256 KiB ring
     (gate xtable RED, replay_dropped 1329) -- replay cannot evict dirty records, so a rebuild
     is only safe when it is really needed.  Rollback journal: drop the cache on data_version.
     Counter `snapshot_rehydrate`.
  3. **Durability (single connection)**: an UPDATE that declined buffering (UpdateCell refused
     at the mini-page cap / stalled ring, or SAVEPOSITION) took the same-size overwrite fast
     path BEFORE the pre-mutation flush, while the key had a newer dirty logged record; the WAL
     kept that op with no CLEAR after it, so recovery / rollback / readers resurrected the old
     value.  Fix: `bf_update_declined` flushes the table first for base-cell rows too.
- Results: mconn 400/400 (60 seeds x default, 256 KiB ring, readfull, adaptive, 8 readers,
  128 KiB + 8 readers; 20 SQLITE_DEBUG), replay_dropped 0.  Gate `--full` GREEN 51/51.
- Open: deferred commit (`bf_group_commit>1`) with several WRITING connections is unsupported;
  rollback-journal multi-connection is not exercised by the oracle (WAL only); a
  single-connection crash repro for bug 3 would make it visible to the crash oracle too.

### 2026-10-12 (cont.) — Claude Opus 5.5 — correctness debts: replay never drops (`0840996`)

- Owed crash-oracle runs done, all clean: SQLITE_DEBUG seeds 9-60; debug + 256 KiB ring 30;
  debug + promotion 100 30; `bf_read_record_cache=0` 30; `bf_adaptive_full=2` 30.
  `ring_repro.sh` under a SQLITE_DEBUG bfbench: clean.
- **Owed reproducer found the loss it was meant to find.**  `bench/replay_fit_repro.sh`: a writer
  killed after 12,000 buffered single-row UPDATEs (autocheckpoint 0), recovered with
  `bf_cache_size=262144` set before the first read -> 9,661 survive, `replay_dropped` 2339.
  Replay cannot evict what it writes, so ANY rebuild (recovery, rollback, a reader's
  snapshot rebuild) into a ring smaller than the committed-but-unmerged set lost records.
  Fix: `sqlite3BfCacheReplayBound` sizes the replay; the rehydrate (cache already empty)
  rebuilds the ring at the configured size or the next power of two that holds it, shrinking
  back later; only with no open cursor (it frees ring memory).  Counters `ring_grow`,
  `ring_peak`.  Any remaining drop -> SQLITE_FULL (never a silent answer).  Mutant with growth
  disabled now fails loudly.  NOTE for the benchmarks: a grown ring exceeds the memory budget;
  campaigns must report `ring_peak` (it should equal the budget in every quotable run).
- Side finding, not fixed: `BfCache.nDirty` is never decremented, so the public resize refuses
  after a connection's first write (PRAGMA bf_cache_size cannot take effect then).
- The checkpoint-architecture decision (§4.3) is still the owner's; this stopgap keeps it
  correct at a memory cost in the pathological case (rebuilding connection's ring smaller
  than the dirty set).

### 2026-10-12 (cont.) — Claude Opus 5.5 — WAL under direct I/O (`28d0d2b`)

- Owner: direct I/O for the WAL is required for consistent write measurements.  `--direct-io`
  now covers the WAL: aligned covering reads; read-modify-write of whole blocks with a
  process-wide tail-block cache (appends cost no reads; bytes past the log generation's
  high-water mark are dead and zero-filled); write-combining so each block reaches the device
  about once (device/logical 1.00-1.08 at NORMAL; 1.44-1.78 at FULL, where the per-commit sync
  forces the partial block, as a real fsync does).  New `dio.wal_*` fields + WAL mincore proof.
- Verified on 4 write configs x stock/bf x buffered/direct: identical `.dump`, integrity ok,
  0 RMW reads, WAL never resident.  **Every write-arm number before `28d0d2b` used a buffered
  WAL** (checkpoint backfill read WAL frames from the OS cache): re-measure, do not mix.
- Discussed, not built: Option A' checkpoint (materialise from the WAL index, not the cache);
  write amplification needs sub-page record frames (#1) + records surviving restart (#2) --
  both collide with locked decisions; plugging the reference in as SQLite's B-tree is months
  (no txns/rollback/reverse scans/FFI) -- a standalone reference calibration run is the cheap
  alternative (owner: yes, next).

### 2026-10-12 (cont.) — Claude Opus 5.5 — incremental invalidation of a reader's record cache

- Problem (read priority): every foreign commit made each reader rebuild its WHOLE record
  cache (ClearCache + replay of every logged op), so readers beside a busy writer ran cold.
- Built: `sqlite3WalBfCatchUp` now also lists the pgnos the new frames change -- page frames'
  pgnos and the leaves of record ops (incl. CLEAR) -- for the range (old snapshot, new].
  `sqlite3BfBtreeSnapshotAdvance` drops only those leaves (mini-page, full page, leaf bit, X1
  tallies) and replays each one's committed ops after its last CLEAR (`sqlite3BfCacheReplayPages`)
  -- exactly what the full rebuild does for that leaf; every other leaf is already what the
  rebuild would produce.  Falls back to the full rebuild when the list does not cover exactly
  the range (log restart/new salt, gap, >16384 entries, file shrank), when this connection holds
  records the log does not (deferred-commit carry/open batch, unlogged records, prune pending),
  a cursor is open, or the replay does not fit (the full rebuild resizes the ring).  Ablation
  `SQLITE_BF_NO_INCR_INVALIDATE` (SUT `bf_fullinval`); counters `snapshot_incremental`,
  `snapshot_incr_pages` (bf_cache_stats).
- Correctness: gate --full GREEN 51/51; mconn oracle 96 release + 32 debug runs over 7 configs
  (ring 256 KiB, autockpt 20/50, promo 100, read_record_cache=0, adaptive, 8 readers with a
  128 KiB reader ring) + 6 readers in full-page mode with 15% big values: all clean, ~98% of
  snapshot changes take the incremental path; replay_fit_repro OK.
- Oracle hole found by mutation: dropping the record-op leaves is caught at once; dropping the
  page-frame pgnos passed every seed, because the oracle's values (<=300 B) always buffered.
  `mconn_oracle` now writes 3% values of 2.5-6 KB (page path; `MCONN_BIGPCT`).  Even so -- and in
  two directed tests (page-path writes on clean leaves; a flush that rebalances into siblings
  the reader holds as full pages) -- the page-frame half was never NEEDED: every leaf whose base
  changed also got a CLEAR.  It stays: "every base change is a page frame" is a WAL guarantee,
  "every leaf change logs a CLEAR" only an observation.  Costs ~2x leaves listed, mostly
  interior/overflow pgnos with no cache entry.
- Micro (not quotable: 1 thread, buffered, in RAM, 100k rows x 100 B, zipf 0.99 scrambled,
  16 MiB ring; READER statements timed only; writer = 1-row UPDATE commit every E reads):
  E=10: stock 273k/s, full-drop 40k/s (miss 10%), incremental 255k/s (miss 0.07%);
  E=100: 350k / 205k / 359k; E=1000: 382k / 353k / 377k.  The remaining mixed-loop gap at E=10
  (stock 195k vs 161k) is the writer's commit path, not the reader.
- Next: the threaded multi-reader driver (`bfbench --threads`) to measure this under direct I/O.
- Follow-up (owner: "can the write work reach stock on a mixed workload?"), same micro, E=10,
  writer statements timed: stock 12.5 us/commit, BF 20.9 (autockpt 1000); with autockpt=0
  stock 12.0, BF 17.6.  So ~40% of the writer gap is checkpoint materialisation, ~60% is
  commit-path CPU with no checkpoint at all.  BF writes ~1.27 frames/commit (record frame +
  some page frames) vs stock's 1.0 -> 25% MORE WAL bytes for 1-row commits under the locked
  page-sized frames.  Reader-only gap at E=10 (254k vs 295k/s) = catch-up preads + replay.
  Not profiled yet (a perf run sampled setup code only; redo with the loop isolated).

### 2026-10-13 — Claude Opus 5.5 — writes: commit-path profile, merge-on-full (branch `writes-commit-path`)

- Method: writer-only loop (100k rows x 100 B, one 1-row UPDATE per commit, prepared, pinned
  to a P-core).  Wall time on this laptop swings +-10% run to run, `perf stat` instruction
  counts multiplex on the hybrid CPU (not deterministic), callgrind is exact but counts
  `rep stos` per byte (a 4 KB memset shows as ~4k instr).  So: callgrind for exact deltas,
  perf cycles restricted to the measured loop (setup excluded) for attribution.
- `3c6fa09` merge-on-full: a buffered write refused because the target leaf's own mini-page is
  full now merges THAT leaf and retries (the reference's behaviour) instead of flushing the
  whole table (~2,500 leaves, 9% of writer CPU).  Page frames 13,528 -> 5,928 per 100k commits.
  Ablation SQLITE_BF_NO_LEAF_MERGE; counters leaf_merge, leaf_merge_escalate.
- LATENT BUG found and closed: any single-leaf merge (item 3's merge-on-eviction too) can run
  balance_nonroot over a sibling that still holds dirty records; they stay keyed to the sibling
  while their base cells may move, and a point read returns the older base value.  New counter
  dirty_balance (ForgetPage); every single-leaf merge escalates to the table sweep when it
  moves.  Observed: 1 in a 30k-commit run with a 256 KiB ring.  The btree.c:9761 comment had
  named the gap since Phase 1 ("will need re-routing here").
- Exact-match seek: one mini-page probe answers tombstone + shadow (was two searches);
  -252 instr/commit.  Dead sqlite3BfBtreeKeyDirtyOp removed.
- Where the writer gap is (autocheckpoint OFF): stock 10,989 instr/commit, BF ~20,100.
  Per-commit real time beyond stock: the seek probe's first touch of a cold mini-page (~1.3 us
  incl. IsDirty -- structural: an update touches the leaf AND its mini-page), own-frame index
  ingestion ~0.6 us (cold per-page op arrays that grow without bound while the log never
  restarts; also heap outside the BF budget), merges 0.36 us (real write-back), LogAllDirty
  0.34 us (serialisation).
- With the DEFAULT autocheckpoint (1000) the picture is different: stock 3.25 us/commit, BF
  10.19 us (3.1x).  bfCheckpointMaterialize = 3.4 us/commit: every checkpoint applies every
  dirty leaf (~2,500) as WAL page frames, then backfills them.  Checkpoint architecture is the
  dominant write cost, not the commit path.  Per the agreed order it waits for the threaded
  driver + direct-I/O measurement.  Note for that decision: records surviving a log restart
  (#2) does NOT need sub-page frames -- re-logging the still-dirty records into the new
  generation packs ~34 x 120 B records per 4 KB frame (2,500 records ~ 75 frames vs 2,500 page
  frames today), so it may fit the locked page-sized-frame format.
- Gate --full GREEN (both commits); mconn sweep 104 + 48 runs clean; bench/mconn_sweep.sh added.
- Design proposal written: `docs/design/persisted-mini-pages.md` -- at checkpoint, store each
  changed leaf's dirty records in an internal table `sqlite_bf_store` (WAL record-batch codec,
  new op PERSIST, payload v5) instead of merging ~2,500 leaves; close still materialises, so a
  db at rest stays a plain SQLite file.  Rejected first: re-logging records into the new WAL
  generation (a kill between the restart's header write and the frames loses records committed
  long ago).  Reference: never resets its WAL; its CPR snapshot writes unmerged mini-pages to a
  separate file.  Awaiting owner approval (reopens "BF data on disk only in WAL record frames").
- Design v2 (owner rejected the hidden table: "modifying base file format is the correct way to
  go, fuck compatibility"): native MP page type (0x10) packing leaves' dirty records, chain
  anchored in header bytes 72-83 (head + persist epoch), format version 3, segments per persist
  with tombstones for leaves CLEARed since the last persist, no reset while records are newer
  than the last persist, close persists instead of writing back.  `docs/design/persisted-mini-pages.md`.
- Write plan (owner: compatibility no constraint, follow the reference, keep durability):
  `docs/design/write-path.md` supersedes the MP-slot design.  The record log moves into
  database LOG PAGES written through the pager (new page type, seq-ordered entries, chain in
  header bytes 72-91): stock WAL frames again, stock checkpoint (no write-back), recovery =
  stock + chain replay, readers invalidate by seq across resets, log GC/compaction as the
  incremental analogue of the reference's CPR snapshot.  Stages W0-W5; W5 (delta frames)
  only if W4's direct-I/O numbers say WAL volume still matters.  Awaiting owner decisions
  (section 13).

### 2026-10-13 (cont.) — Claude Opus 5.5 — BEGIN CONCURRENT merged (branch `begin-concurrent-exp`, worktree ../bc-exp)

- Owner: experiment with upstream BEGIN CONCURRENT; hypothesis: its page-level false conflicts
  are amortised by mini-pages (buffered writes do not modify leaf pages).
- Merged upstream `begin-concurrent` 8a1edc2f3 (branch-only diff vs trunk merge-base 0e62f142b)
  by per-file 3-way merge; 13 conflicts, `78a63a25a`.  Gate --full 51/51, mconn 48/48.
- First result (`bench/concurrent_conflict.c`, rows 500/501 on one leaf):
  stock+BC: same row -> 2nd commit rejected; different rows -> 2nd commit rejected (FALSE
  conflict).  BF+BC: different rows -> both commit (hypothesis holds), SAME ROW -> BOTH COMMIT,
  v=1: LOST UPDATE.  BC validates pages read against page frames committed since the
  snapshot; buffered writes produce record frames only, so record-level validation is needed.
- Next: record-level validation (read set of keys/ranges per BF table, checked against record
  ops committed since the snapshot at walLockForCommit), cache rebase that keeps the txn's own
  records, a multi-writer serialisability oracle, then a threaded driver: abort rate and
  throughput, stock+BC vs BF+BC.
- Design doc: `docs/design/concurrent-engine.md` -- row-level OCC (read sets incl. absent keys
  and ranges, private write sets, system transactions for merges), a logical + complete +
  idempotent op log (CLEAR and rollback rehydrate retired), own log format with durable group
  commit (fresh block per flush, no in-place rewrite), page index by LSN, mini-page region +
  fuzzy checkpoint, per-page LSN as an optimisation only.  Stages C1-C5 (C1-C2 carry the
  thesis claim).  write-path.md marked superseded.  Awaiting owner decisions (section 13).
- begin-concurrent-exp is now THE working branch (worktree removed; main checkout switched).
  SUTs: every plain SUT builds with -DSQLITE_OMIT_CONCURRENT; new stock_bc / bf_bc keep BEGIN
  CONCURRENT (build_suts.sh); runner/report treat stock* alike and add a bf_bc/stock_bc table.
- Stock equivalence after the merge: CORRECTNESS done -- pristine 3.52.0 shell vs merged-tree
  stock (OMIT_CONCURRENT): 45 generated workloads (12 generators x seeds), byte-identical output.
  PERFORMANCE pending (owner: no benchmarks on this machine for now).  A first 4 s pass
  (configs/equiv_bc.json, unquotable: powersave, spreads to 91%) showed a possible systematic
  write-path difference (ycsb_a p99.9 0.7 ms pristine vs 11 ms merged stocks) -- to settle with
  a pre-merge stock (`26c168be8`) in the same run.  Pristine build kept at ../.pristine352.

### 2026-10-13 (cont.) — Claude Opus 5.5 — C1: row-level validation for BEGIN CONCURRENT (correctness)

- New oracle `bench/mwriter_oracle.c` (K writers, BEGIN CONCURRENT, model in commit order;
  read-only txns serialise at their snapshot; counts FALSE conflicts) + `bench/mwriter_sweep.sh`.
  Stock+BC passes (validates the oracle): **97% of its refusals are false conflicts**.
- Built (docs/design/concurrent-engine.md C1): row-level read set per concurrent txn (point keys
  incl. absent, scan spans, count = whole table) recorded by thin wrappers on the btree cursor
  entry points; commit-time scan of other txns' record frames under the write lock (after
  upstream's page check), which also ingests them so the record index has no gap; cache rebase
  after commit via incremental invalidation; BF-served reads mark their leaf in upstream's page
  read set; blind insert off inside concurrent txns; upstream's page loop skips record frames
  (it called PagerLookup(0)).  Counters conc_validated / conc_conflicts / conc_ops_tested.
- Conflict rules the oracle forced (all consequences of records keyed by LEAF + CLEAR, i.e. the
  current format; P1/P2 of the design remove them): another txn's op on leaf L conflicts if WE
  wrote page L (merge/split/rebalance moved its key) or merged L; another txn's CLEAR(L) is a
  LOGICAL change (it deletes buffered-only rows with no page frame) and conflicts if we read or
  wrote L.
- **Pre-existing durability bug found and fixed** (not concurrency-specific):
  bfCheckpointMaterialize decided "nothing buffered" from a STALE cache before beginning its
  write txn; a reader's checkpoint (sqlite3_close runs TRUNCATE) then reset the log and erased the
  writer's committed record frames.  Repro `bench/stale_ckpt_repro.c` (pre-fix: 549/550 rows;
  fixed: 550).  Fix: begin the write txn first (cache caught up), then decide.
- Also: walFrames now advances the ingest watermark and touch list over the committer's own
  frames (a commit with page frames used to break incremental invalidation's continuity).
- Results: gate --full 51/51; mconn 48/48; mwriter 240 release + 48 debug runs, 0 failed.
  bench/concurrent_conflict.c: BF+BC now refuses the same-row update and commits two rows on
  one leaf (stock+BC refuses both).
- NOT done: the false-conflict claim.  BF still refuses ~97% falsely in mwriter: ~3/4 by
  upstream's PAGE check -- our own page writes (range-scan table flush, page-path insert
  fallback -> table flush, merges, checkpoint materialise) -- and ~1/4 by row-level
  over-approximation (absent point seeks widened to the neighbour key; leaf-granular CLEAR/write
  rules).  Next: stop page writes inside concurrent txns where possible, point seeks without
  widening, then measure.
- Gate (owner: yes): + repro:stale_ckpt and mwriter (quick: 32 runs; full: 96 release + 32
  debug), drivers compiled per run from a snapshot of sqlite3.c inside their tasks.  Quick
  15/15 in 27 s; full 54/54 in 107 s (no wall-time change: they overlap difftest).

### 2026-10-17 — Claude Opus 5.5 — C1 false conflicts: an insert regression, and two replay-capacity bugs it was hiding

- **Where BF's false conflicts came from (measured, gdb on `bfFlushOneMiniPage`):** 2009 of 2012
  page flushes in a 3,000-op mwriter run came from ONE line, the "declined update" guard added in
  `61602bf` (2026-10-12) to `sqlite3BtreeInsert`.  It tested only `curIntKey`, so **every INSERT
  of a new key into a table holding buffered records flushed the whole table**, before the
  insert-buffering block could take it -- not a concurrency issue: two single-row INSERTs in a
  plain transaction merged every dirty leaf (`merges` 0 -> 1 per extra insert).  Every write
  number taken since `61602bf` on an insert arm carries this.  Fix: the guard now requires the
  cursor to be ON the row being overwritten (the same-size overwrite fast path's own condition,
  the case it was written for).
- Removing it exposed two **replay-capacity** bugs (committed-record loss: `replay_dropped`, then
  SQLITE_FULL on the next read or reopen):
  1. *Concurrent writers overfill a leaf.*  Each BEGIN CONCURRENT writer fills a leaf's mini-page
     from its own snapshot; the union of what they commit can exceed one mini-page, and replay
     has no fallback.  New `sqlite3BfCacheLeafFits` replays SIZES only, in replay order (index ops
     after the last CLEAR, then the other commits' ops on that leaf, then our unlogged records,
     key order) against the largest class <= `BF_MAX_MINI_GROW`; called at the end of the commit
     scan (new op -2 of `walBfConcurrentScan`'s callback, which also gained `nVal`) for each leaf
     both we and another commit wrote since our snapshot.  No fit -> SQLITE_BUSY_SNAPSHOT; the
     retry sees the full mini-page and merges it first.  Counter `conc_nofit`.
  2. *Replay order is not mutation order* (single-writer too, mwriter seed 12): a commit's records
     replay in KEY order; the writer applied them in mutation order.  Writer at the cap: grew key A
     into the room a dropped clean record left, then inserted key B; replay inserted B (fits),
     then could not grow A.  Fix: a replay may grow a mini-page to the page-sized last class
     (`BfCache.bReplayGrow`, `sqlite3BfMiniPageSizeClassFor` gained `maxGrow`) -- every writer
     state fits the cap and a mid-commit replay state holds each key at its before-or-after value,
     so it needs at most 2x the cap; `bfReplayShrink` puts the page back under the cap after the
     leaf's replay; a live dirty write refuses a page still over the cap (merge-on-full), else the
     bound is gone (seed 16, 8 writers).  Not covered under `SQLITE_BF_NO_MINI_CAP` (cap = page).
  Also: a full mini-page of only dirty records now compacts when it has dead bytes
  (`sqlite3BfMiniPageHasHoles`), and a write-back DELETE refused by a full mini-page merges that
  leaf (merge-on-full) instead of flushing the table.
- **Tooling:** `gate.py` now refuses a binary older than `build/sqlite3.c` -- `sqlite3_buf` had
  been 4 days stale, so the differential suite under every gate since 2026-10-13 tested old code.
  `mwriter_oracle` `MW_LOG=1` prints `sqlite3_log` (upstream names the conflict page).
- **Results (mwriter, 20k ops, NOT a benchmark -- conflict counts only):**
  4 writers, seeds 1-3: BF false conflicts 1499/1459/1505 -> 110/127/109 (stock+BC 1459/1468/1463);
  commits 2090 -> 3452 (stock 2133).  8 writers: BF 2273-2877 commits, 689-1314 false conflicts
  vs stock 1632-1661 / ~1910.  What is left at 8 writers is merge-on-full that splits a leaf and
  escalates to a table flush (`bfEscalateIfMisplaced`, the dirty-sibling rule): physical work,
  which the design moves into system transactions with logical keys (C2/C3, P1/P4).
- Correctness: gate --full GREEN 54/54 (fresh binaries); mwriter 768 release runs (seeds 1-32 x 3
  modes x 8 configs) + 128 SQLITE_DEBUG runs clean; mconn sweep 96/96 clean.
- **C1 status: done for the current format.**  Next: C2 (private write sets + durable group
  commit), per docs/design/concurrent-engine.md.

### 2026-10-17 (cont.) — Claude Opus 5.5 — C2a: incremental ROLLBACK (P3); a seek-shortcut read bug

- **C2a, design P3 for per-connection caches.**  Each connection's cache is already private to
  its transaction; what P3 actually retires is the FULL rebuild every ROLLBACK paid (empty the
  cache, replay every committed op in the log) -- and under BEGIN CONCURRENT every refused
  commit is a rollback.  `sqlite3BfBtreeRollbackIncremental` drops and replays only what the
  transaction touched: leaves `sqlite3BfRecordWrite` wrote to (new per-txn touch list
  `BfCache.aTxnPg`, armed by `sqlite3BfTxnBegin` when a write txn starts), the pager's dirty
  pages captured before the pager rollback (`sqlite3PagerBfDirtyPgnos`; stale full-page copies
  and leaf bits), and merged leaves (`aFlushed`).  Same drop+replay as incremental invalidation
  (`bfDropReplay`, factored out of `sqlite3BfBtreeSnapshotAdvance`).  Falls back to the full
  rebuild on: touch-list overflow (`BF_TXN_PG_MAX`), flush OOM, unlog overflow, any pager spill
  during the txn (spilled pages leave the dirty list), group-commit carry/open batch/staged
  payload, prune pending, replay not fitting.  `sqlite3BfBtreeRollbackCanIncr` decides BEFORE
  the pager rollback, because the full path empties the cache first (the first version replayed
  into an already-emptied cache: mwriter caught it at once).  Savepoint rollbacks keep the full
  rebuild.  Counter `rollback_incremental`; ablation `SQLITE_BF_NO_INCR_ROLLBACK`.
  Coverage: gen_rollback_stress takes the new path for ~80% of its rollbacks.
  **Mutation test:** drop the record-write list -> mwriter fails 4/4 seeds; drop merged leaves ->
  difftest 13 divergences; drop pager-dirty pages -> nothing caught (1080 difftest runs incl.
  readfull/adaptive) -- kept on the argument (full-page copies and leaf bits of pages the txn
  modified), recorded here as an oracle hole.
- **Read bug, pre-existing since write-back delete / D3 (default config, single connection):**
  SQLite's `sqlite3BtreeTableMoveto` shortcuts for an already-positioned cursor answer from base
  cells: "next cell is key+1" (via Next) served a tombstoned or shadowed base cell, "cursor at
  last cell" would miss a buffered append.  `DELETE FROM t WHERE k=101; SELECT k FROM t WHERE k
  IN (100,101)` returned 101; after `UPDATE t SET v='new201' WHERE k=201`, `... k IN (200,201)`
  returned the OLD value.  Both shortcuts are now skipped while the cache holds buffered records
  (`bfCursorMayHaveBuffered`).  No generator ever sought consecutive keys on one cursor:
  `gen_update_stress.py` now adds IN-list reads on consecutive keys (no extra rng call); the
  pre-fix binary diverges on 52/54 of its runs, the fixed one is clean.
- Correctness: gate --full GREEN 54/54; mconn 96/96; mwriter 576 release + 96 SQLITE_DEBUG runs.
- Next: C2b, durable group commit across in-process BEGIN CONCURRENT writers (needs a threaded
  driver; see docs/design/concurrent-engine.md section 3.2).

### 2026-10-17 (cont.) — Claude Opus 5.5 — C2b step 1: a threaded oracle, and three concurrency bugs it found

- **New oracle `bench/mt_oracle.c` + `bench/mt_sweep.sh`** (gate: `mt:release`, quick 1 seed / full
  4 seeds x 8 configurations): T threads, own connection each, BEGIN CONCURRENT bank transfers
  with retry, 3% `PRAGMA wal_checkpoint`, 12% read-only snapshot sums; invariants: constant
  total in every snapshot, final balances equal what the per-thread commit logs moved, hist rows
  = exactly the committed transfers, integrity_check, all again after a reopen.  mwriter
  interleaves on one thread, so none of the bugs below was reachable by it.  `MT_LOG=1` prints
  `sqlite3_log`.  Stock+BC passes (validates the oracle); at 4 threads BF retries 4-5x less
  than stock (row-level validation, real threads; not a benchmark).
- **Bug 1 -- checkpoint backfilled unmaterialised record frames (committed-data loss).**  The
  checkpoint materialise commit flushes every buffered record into pages under the write lock,
  then releases it and backfills up to the CURRENT head.  Record frames are kept out of the
  wal-index, so the backfill simply skips them -- including record frames another connection
  committed after the materialise, which are in no page.  nBackfill==mxFrame then allows a log
  restart, which erases them.  Needs only a checkpoint racing a commit: a reader's checkpoint
  (e.g. at close) beside a single writer hits it too.  Fix: `Wal.bBfCkptCap` -- the materialise
  commit sets a cap (its own frame, `sqlite3WalBfSetCkptCap`); `walCheckpoint` backfills no
  further; a restart since then caps at 0.
- **Bug 2 -- catch-up read frames a writer was overwriting (SQLITE_CORRUPT, line 83988).**  A
  snapshot on WAL read-mark 0 reads the db file only (log fully backfilled), so a writer may
  restart the log meanwhile; `sqlite3WalBfCatchUp` still read those frames and found another
  generation's salt.  Fix: at read-mark 0 forget the record index instead of reading -- with bug
  1 fixed every record op there is in a page.
- **Bug 3 -- BEGIN CONCURRENT renumbers pages after their records were logged.**  When another
  transaction committed the same new page numbers, `btreeFixUnlocked` relocates this
  transaction's new pages (relocatePage), AFTER `LogAllDirty` logged records keyed to their old
  numbers -- which replay onto the other transaction's pages (debug assert in relocatePage).
  Fix: `sqlite3BfBtreeFlushNewPages`, from `sqlite3BtreeExclusiveLock` before validation, merges
  every dirty mini-page of a page >= `pMap->iFirst` into it and drops those pages' CLEARs (no
  committed op can be keyed to a page this transaction allocated; a CLEAR under a number that then
  changes would erase the other transaction's records); relocatePage forgets clean BF state for
  both numbers.
- Results: before, ~7% of 4-thread release runs failed (bugs 1/2) and 3 of 200 debug runs
  asserted (bug 3).  After: gate --full 55/55; mt 240 release + 160 SQLITE_DEBUG runs, 0 failed;
  mconn 96/96; mwriter 384 runs.  Not yet run: ThreadSanitizer over mt_oracle (next).

### 2026-10-17 (cont.) — Claude Opus 5.5 — narrowed merge escalation; TSan clean; group commit to the owner

- **ThreadSanitizer** (clang-22; note `clang` on PATH is a lean4 toolchain without libc headers --
  use `/usr/bin/clang-22`) over `mt_oracle`, 4 and 8 threads, 5 configurations: 0 reports.
- **Escalation narrowed.**  A single-leaf merge whose balance reached dirty siblings used to sweep
  the whole table (`bfEscalateIfMisplaced`); now `sqlite3BfBtreeForgetPage` lists those siblings
  (`aMisplaced`, 32 slots) and only they are merged, repeated while merges disturb further
  siblings; overflow / foreign root / protected slab / 8 rounds fall back to the table sweep
  (new counter `leaf_merge_escalate_table`).  mwriter 8 writers seed 16: commits 2273 -> 2760,
  false conflicts 1314 -> 839 (seed 1: 2877 -> 2781, about flat).
- **Oracle hole closed:** no generator ever produced a dirty-sibling balance (`dirty_balance` 0 in
  every one).  New `bench/gen_balance_stress.py` (in difftest's buf suite): full base leaves +
  full mini-pages on neighbours; 145-198 dirty balances and 7-11 escalations per run.
  Mutation (escalation skipped): 72/216 divergences; the narrowed version: 216/216 clean.
- **Group commit:** written up as an owner decision, `docs/design/concurrent-engine.md` section
  14 (options A-D; recommendation D: leave it to C4's own log, go to C3).
- Correctness: gate --full 55/55 (difftest now includes gen_balance_stress); mt 120 release + 80
  debug runs; mconn 96/96; mwriter 576 release + 96 debug.

### 2026-10-17 (cont.) — Claude Opus 5.5 — deferred commit never applies to BEGIN CONCURRENT

- `bf_group_commit=8` (deferred commit) with several BEGIN CONCURRENT writers lost updates: a
  deferred commit is acknowledged but in no log, so other connections and their validation read
  the state before it (mt_oracle: snapshot totals off at once; mwriter: fails within 30 ops).  A
  concurrent transaction's commit now always stages (`bfGroupStage`, open batch included).
  Deferral stays single-writer, as D2 defines it.  Both multi-writer sweeps now carry a
  `bf_group_commit=8` configuration.  Gate --full 55/55; mt 90; mconn 96; mwriter 432.
- **C3 not started:** it retires CLEAR and "one SQLite WAL, page-sized frames", which CLAUDE.md
  lists as locked decisions; docs/design/concurrent-engine.md section 13 asks the owner to
  approve P1-P5 first.  Next, within the approved scope: a crash oracle with concurrent writers
  (design section 10).

### 2026-10-17 (cont.) — Claude Opus 5.5 — crash oracle with concurrent writers; a WAL recovery bug (any process with a used heap)

- **New: `mt_oracle.c` crash mode** (`MT_KILL_MS`, `MT_ITERS`; gate task `mt:crash`): fork a child
  running the threaded BEGIN CONCURRENT workload, SIGKILL it at a random moment, recover in the
  parent, check integrity, the invariant total, ATOMICITY (every balance = 1000 + what surviving
  hist rows moved) and DURABILITY of acknowledged commits (the child appends "thread seq" to an
  ack file after each COMMIT returns; a process kill loses no OS buffers, so in the default
  durable mode none may be missing).  Iterations accumulate on one file.  `MT_SAVE=dir` keeps the
  post-kill files, `MT_CHECKONLY=iter` replays the check.  Stock+BC passes.
- **Bug (pre-existing, not concurrency-specific): WAL recovery used a dirty scratch buffer.**
  `walIndexRecover` builds each wal-index block in a reused private buffer and relied on
  `walIndexAppend`'s idx==1 case to zero it.  When a block's first frame is a BF record frame
  (never appended), the block kept the buffer's previous bytes.  Stock's dead-writer cleanup
  (`walCleanupHash`) scrubs that incidentally -- but only when a commit precedes the block's first
  page frame within the block (it returns at once for hdr.mxFrame==0, and cleans the block of
  mxFrame, not the current one).  The stale entries mapped pages to wrong frames: torn
  transactions (atomicity failures), btreeInitPage errors, SQLITE_CORRUPT from the collision
  check.  Every crash oracle recovers in a FRESH process, whose scratch is zeros, so none saw it;
  mt crash mode recovers in its long-lived parent and failed nearly every run (even a replay of
  the saved files in a new process passed -- the clue).  Fix: zero the block's aPgno/aHash in the
  private buffer before scanning it.  Deterministic repro `bench/recover_heap_repro.c` (gate
  `repro:recover_heap`): first transaction after a TRUNCATE checkpoint writes a buffered row and a
  page, process exits without closing, a process with a dirtied heap deletes the -shm and opens:
  "database disk image is malformed" before, OK after.
- Crash mode after the fix: 80 kills over 8 seeds, plus 10 kills each under a 256 KiB ring,
  autocheckpoint 50, readfull, group commit 8, 128 KiB ring + autockpt 20, synchronous=FULL, 8
  threads, and 6 under SQLITE_DEBUG: all clean.
- Correctness: gate --full GREEN 57/57 (now with repro:recover_heap and mt:crash); mt 72; mconn
  96/96; mwriter 324.
- **Gate runs under `MALLOC_PERTURB_`** (full tier: every task but difftest; `--perturb all` adds
  it; quick: off).  Every oracle opens/recovers in a fresh process whose heap is zeros, which is
  why the recovery bug above survived them all; glibc's perturbation makes each allocation junk.
  Validated: the unfixed build with the repro's own heap-dirtying disabled passes plainly and
  fails under `MALLOC_PERTURB_=165`.  The whole full gate (`--perturb all`) is green, 301 s; the
  default full tier takes 149 s (was 131 s).

### 2026-10-17 (cont.) — Claude Opus 5.5 — power-loss oracle with concurrent writers

- `mt_oracle.c` crash mode gains `MT_POWER=all|subset|torn`: plvfs's undo-log shim made
  thread-safe (one undo stack per file PATH -- an fsync on any handle makes the file durable --
  and all writes/truncates/syncs serialised under one mutex, so the cut is exact).  The child
  cuts its own power at its first file event after a random delay.  Checks: integrity,
  invariant, atomicity always; `MT_FULL=1` (with `synchronous=FULL`): every acknowledged commit
  survives; otherwise the survivors are a per-thread prefix.  Gate task `mt:power` (all + torn,
  NORMAL + FULL).
- Results: stock and BF pass all 12 mode x sync combinations (8 cuts each).  The oracle has
  teeth: `synchronous=OFF` and `NORMAL` checked as FULL lose acknowledged commits at once.
  Design section 10's crash and power-loss items for concurrent writers are now covered for the
  current format (mid-group-flush awaits group commit).  Gate --full 58/58, 158 s.
- libFuzzer (ASan+UBSan, SQLITE_DEBUG; `clang` on PATH is lean4's -- use /usr/bin/clang-22 and
  /usr/bin/clang++, and build fuzz_sql.c as C++) over today's amalgamation, 5 min each:
  fuzz_bfwal_recovery 88k, fuzz_sql 64k, fuzz_sql_mconn 94k executions, no findings.
- Open, recorded: no oracle needs incremental rollback's pager-dirty page set (a directed
  leaf-bit-reuse case matched stock with it removed); kept on the argument.  The seek-shortcut fix
  disables SQLite's consecutive-key shortcut whenever the cache holds buffered records (in steady
  state, always): a per-leaf test would restore it -- a perf follow-up, not measured.

### 2026-10-17 (cont.) — Claude Opus 5.5 — threaded oracle: a non-commutative workload

- `mt_oracle.c` transfers now also churn a second table, `scr(id, thr, val)` with a secondary
  index on `thr` (write-through, page-level): each thread owns 300 keys and, in 40% of its
  transactions, inserts / updates / deletes 1-4 of them (25% page-sized values, 2-3.5 KB), with
  20% of those ops inside a SAVEPOINT that is rolled back, plus range reads and index counts --
  every read checked against an exact per-thread model of committed state + the attempt's own
  writes; the end state compared row by row.  Crash/power mode: the child appends each attempt's
  churn ops to `<db>-intent` BEFORE its COMMIT; the parent rebuilds each thread's expected rows
  from the surviving prefix (hist seqs 0..k, now also checked to be contiguous for kills) and
  carries the result into the next iteration.  Mutation (drop the last surviving seq from the
  rebuild): fails at once.
- Results: stock and BF clean -- sweep 54 release + 27 debug runs, 40 kills, 48 power cuts (all /
  torn / subset x NORMAL / FULL).  BF retries 65-151 per 6,000 transfers vs stock 710-745 (not a
  benchmark).  Gate --full 58/58 in 154 s.

### 2026-10-17 (cont.) — Claude Opus 5.5 — soak: an UPSTREAM BEGIN CONCURRENT bug; bf_cache=OFF refused

- **Soak** (`mt_sweep` over fresh seeds + kill/power loops, 30 min, machine saturated): BF failed
  18 times -- "database disk image is malformed" in a transfer, or SIGSEGV/SIGABRT.  Every core is
  in BEGIN CONCURRENT's commit-time relocation (`btreeFixUnlocked` -> `btreeRelocateRange` ->
  `allocateBtreePage`): after the snapshot upgrade, page 1 said the file had ~280 pages while it
  had 1,742, and the free-list walk then followed garbage (page 19,713; NULL page deref).
- **Not BF:** the same soak against stock+BC (`-DSQLITE_OMIT_BF_CACHE`, this tree): 11 failures in
  15 min; against PRISTINE upstream begin-concurrent (`8a1edc2f3`, built in a scratch worktree,
  untouched): 17 failures in 15 min, same signatures.  It needs heavy CPU contention (60+ runs at
  normal load stay clean) and appeared once the oracle's churn table started freeing pages
  (deletes of page-sized values -> free-list reuse during relocation).  Recorded as an upstream
  defect affecting the stock_bc baseline too; not fixed (owner rule: stock is not modified).
  A first hypothesis -- stale BF full-page copies read after the snapshot upgrade -- led to a
  defensive change that stays (the commit scan drops this connection's full-page copy and leaf
  bit of every page another commit wrote, before anything reads at the new snapshot) but did not
  change the soak (22 failures).
- **`PRAGMA bf_cache=OFF` is now an error in write-buffering builds.**  The switch is
  process-wide (it swaps the global pcache methods); turned off beside a writer, the writer
  stopped seeing its own buffered rows, and a TRUNCATE checkpoint then erased them (101 -> 100
  rows, reproduced).  Stock comparisons use the separate OMIT build.
- **Trigger isolated:** upstream with the pre-churn oracle -- 0 failures in 15 min; upstream with
  churn but no page-sized values (`MT_SMALL=1`) -- 0.  So overflow/free-list churn under load
  trips it.  **BF with `MT_SMALL=1`: 0 failures in a 30-min saturated soak (seeds 100-290)**:
  every soak failure so far is the upstream defect.  The gate's threaded tasks now set
  `MT_SMALL=1`; run without it only to study the upstream bug.  For the owner: the stock+BC
  baseline is not crash-safe under this workload, which matters for any concurrent comparison.
- Gate --full 58/58.

### 2026-10-18 — owner decisions

- Group commit: **wait for C4** (design section 14, option D).
- **C3 approved**, and with it P1-P5 replace the locked "CLEAR" decision on this branch
  (design doc status ADOPTED; CLAUDE.md locked-decisions note).

### 2026-10-18 (cont.) — Claude Opus 5.5 — C3 built: a logical record log (format v5)

Design doc section 15.  Summary of what landed:
- **Format v5.**  The leaf number in an INSERT/DELETE op is only a hint now.  CLEAR is gone (the
  codec rejects op 2).  `MERGED(root, lo, hi, snap, start)` covers earlier ops on keys in
  [lo, hi], except ops in frames (snap, start).
- **Index by key.**  `BfWalIndex` is keyed by (root, rowid).  Replay applies each key's last
  uncovered op, placed by a descent into the leaf that holds the key now (`sqlite3BfLeafForKey`).
- **Incremental replay works on keys**, in catch-up, BC rebase and incremental ROLLBACK
  (`bfDropReplay`).  The keys come from three places: new ops, the index keys inside new MERGED
  ranges, and every record of a leaf a page frame touched.
- **C1 rules.**  "Op on a leaf we wrote" and "op on a leaf we merged" are retired.  The CLEAR rule
  becomes "a foreign MERGED conflicts with any read in [lo, hi]".
- **Codec tests**: index order, markers, from-frame, MERGED.

Bugs found while building it, all in BEGIN CONCURRENT paths (the single-writer gate was green on
the first run):
1. **The marker's `start` came from the snapshot, not the head.**  It covered other
   transactions' commits, so a row was lost (mwriter seed 2).  Fixed by taking it from the shared
   head (`sqlite3WalBfHeadFrame`).
2. **The commit scan read pages at the old snapshot** after upstream had dropped the stale ones.
   The re-read stale page 9 outlived the snapshot upgrade and served an old row (seed 3).  Fixed
   with a descent that only uses pages already in the cache (`sqlite3BfLeafForKeyCached`), falling
   back to the op's hint.
3. **`sqlite3WalBfHeadFrame` read the wal-index header outside SEH_TRY.**  In the debug build this
   fired an assert; in the release build it aborted on an attached second pager.  This one fix
   accounted for 6 red gate tasks: fullpage_reset, torn_tail, recover, and the mconn checkcommit
   tasks.  It now falls back to the connection's own header when no wal-index is mapped.

Verified:
- `gate.py --full`: 58/58 green.
- mwriter sweep, seeds 5-20 in all three modes: 432/432.
- mt crash mode, seeds 11-13 under MALLOC_PERTURB_: OK.
- mt sweep, seeds 5-16 with MT_SMALL=1: 108/108.

Not measured: per the owner, there are no benchmarks at this stage.

Next is C4: the BF log replaces the WAL, and group commit belongs to it (design section 14,
option D).

### 2026-10-18 (cont.) — Claude Opus 5.5 — C4 approved; C4a: variable-sized record frames (frame waste gone)

Owner approved C4.  **Route (my decision, recorded in design doc section 16):** C4 evolves the
`-wal` file into the design's log in place, rather than writing a new `<db>-log` module.  This
keeps SQLite's proven locking, recovery and checkpoint protocol, and upstream BEGIN CONCURRENT's
page-level validation, which runs over the wal-index.  The design's goals ("checkpoint write-back
and frame waste gone") are reached in the substages C4a-C4d.

**C4a, built:**
- **Variable-sized record frames.**  A record frame is now a 24-byte header plus the batch's used
  bytes rounded up to 8, not a whole page.  Its checksum covers exactly those bytes.
- **Frame offsets come from the wal-index.**  A frame's position is no longer
  `(iFrame-1)*(szPage+24)`.  Each wal-index block gains an `aEnd` array (frame end offsets, in
  8-byte units) at byte 32768, and blocks grow to 64 KB.  The array is written for every frame at
  write time or by recovery, and never zeroed.
- **Unchanged:** frame numbers, the hash, `mxFrame` semantics, and BC validation.
- **Recovery and the unreliable-shm check** read the log through a buffered sequential scanner
  (`WalBfScan`).
- **Every reader of frame offsets now uses the wal-index:** checkpoint, ReadFrame, LockForCommit,
  RewriteChecksums, CatchUp (now wrapped in SEH_TRY), ConcurrentScan and SnapshotRecover.
- **New WAL / wal-index versions (3007041).**  Stock SQLite and older BF builds refuse these files
  instead of misreading them.  Stock builds are textually guarded and keep the old layout.
- **New counter** `wal_bytes` in `PRAGMA bf_cache_stats`.
- `bench/torn_tail_repro.sh` now parses variable frames.

Sanity check (not a campaign): 2,000 single-row INSERT OR REPLACE commits with auto-checkpoint
off.
- -wal: stock 10.5 MB (5.2 KB/commit), BF 208 KB (104 B/commit).
- Before C4a every record-only commit cost at least one 4,120-byte frame.

Correctness: gate --full 58/58 (crash, powerloss including PSOW=0 padding, torn tail, recovery
with a dirty heap); mwriter seeds 1-4 OK.

### 2026-10-18 (cont.) — Claude Opus 5.5 — C4b: the mini-page region (checkpoint write-back gone)

Design doc section 16 has the design.  In short:
- **The checkpoint writes the log's records into the database file, packed, and merges nothing.**
  It does this as a system transaction that appends a region segment; nothing is merged into
  leaves.  A CKPT op then lets every connection fold its record index.
- **Readers seed their index from the region** whenever it was rebuilt from the log alone.
- **Format:** payload v6 (CKPT).  Region entries carry the op's frame.  File read/write version 3
  while a region exists, so stock SQLite refuses the file.
- **Off switch:** `SQLITE_BF_NO_REGION` restores the merging checkpoint.  Auto-vacuum databases
  always use the merging checkpoint.
- **New counters:** `region_checkpoints`, `region_compactions`, `region_pages_written`,
  `region_seeds`.

Bugs found while building it (the oracles caught each one):
1. **O(keys x markers) under the write lock.**  The first version scanned every key against
   every MERGED marker at each checkpoint, and markers accumulate over a long generation.  The
   mt oracle sat at 100% CPU with 7 threads in the busy handler.  Fixed with the CKPT fold and a
   geometric compaction trigger.
2. **Folding dropped keys.**  The rebase identified a state's source op by "frame == 0", which
   was wrong once folds keep frames.  6 keys became 2.  It now identifies the op by pointer.
3. **A KILL ignored BEGIN CONCURRENT exemptions.**  A MERGED marker does not cover ops other
   transactions committed after the merger's snapshot, yet the region KILL erased an older
   segment's entry for one such op; the next seed lost the row (mwriter, 6/6 seeds at
   autocheckpoint 50).  Segments now restate every live key inside a killed range.
4. **Leaving WAL mode lost buffered rows**, and the log survived (forced persistent WAL), so the
   pager reopened it.  Now: merge all, empty the region, delete the log
   (`sqlite3BfBtreeLeaveWal`).
5. **integrity_check relied on the checkpoint merging everything.**  It reported "wrong # of
   entries in index".  It now calls `sqlite3BfBtreeMergeAll`.
6. **Deferred-commit batches were not in the log the region is built from.**  They are now
   logged in a commit of their own first.
7. **A full cache rebuild into a same-size ring hit BF_FULL.**  The previous contents' unlinked
   blocks sat behind a live dirty block at the FIFO head.  Larger replays (C4b keeps more
   buffered) made it fail (mwriter seed 1, small ring).  `sqlite3BfCircularBufferReset`.

Sanity numbers (not a campaign): 20,000 random single-row upserts on 200k rows, default
autocheckpoint.

| | page frames | log bytes |
|---|---|---|
| region checkpoint | 2,973 | 14.5 MB |
| merging checkpoint | 18,742 | 80 MB |

- That is 6.3x fewer page frames and 5.5x fewer log bytes.
- mwriter false conflicts at `wal_autocheckpoint=50`: about 700 per run before, about 170 now.
  Checkpoints no longer merge, so they no longer conflict (P4).

Correctness:
- `gate --full` 59/59.  New gate task `repro:region` (`bench/region_repro.sh`, release and
  debug), and new codec tests: base ops, rebase, CKPT, region codec.
- mwriter seeds 5-16, 3 modes: 324/324.
- mt sweep seeds 5-10: 54/54.
- mt crash, 3 seeds under MALLOC_PERTURB_: OK.
- mt power-cut, torn and lost, FULL: OK.

Next: C4c, durable group commit (design section 3.2), then C4d.

### 2026-10-18 (cont.) — Claude Opus 5.5 — C4c: durable group commit

Design doc section 16 (C4c) has the design.  In short:
- **Deferral.**  A BEGIN CONCURRENT commit under FULL writes its frames and a PENDING
  "writers' head" header in shared memory, releases the write lock, and waits.
- **Leader.**  The first waiter fsyncs once for every frame written so far, then publishes.
  Readers never see a non-durable commit.
- **Switch:** `PRAGMA bf_group_sync` (default 1).
- **Counters:** `group_sync_deferred`, `group_sync_fsyncs`, `group_sync_shared`.

Bugs found while building it:
1. **A TRUNCATE checkpoint restarted the log over pending commits.**  Its "fully backfilled"
   test used the published header.  Restarting erased the commits, and their waiters took the
   salt change for success.
2. **Waiting while holding the read lock livelocked.**  A TRUNCATE checkpoint holding the write
   lock waited for readers, while the waiter spun for the write lock.  The wait now runs at the
   end of `sqlite3BtreeCommitPhaseTwo`.
3. **A commit that starts a new generation must not defer.**  Writing frame 1 can pick new salts
   (`walWriteWalHeader`).  Its pending header then looked stale: the next writer wrote frame 1
   over it, and its own wait took the salt change as published.  This lost about 15% of commits
   at 4 threads when connections closed during the run.
4. **`walTryBeginRead` (via walUpgradeReadlock) compared the writers' head with the published
   header** and retried until SQLITE_PROTOCOL (mt_oracle "locking protocol").
5. **A non-CONCURRENT writer behind pending commits got BUSY_SNAPSHOT and slept in the busy
   handler.**  The region checkpoint now flushes pending commits first
   (`sqlite3WalBfSyncPending`).

Verified:
- `gate --full` 59/59 before fix 5.  After it, 58/59, with one mt run failing "scr range wrong at
  key 218" (seed 3, promotion 100 / scan promotion 100).  That failure did not reproduce in
  about 600 further release runs (that configuration, seed 3 alone, and full sweeps) or in 144
  SQLITE_DEBUG runs.  It is **open**: rate below 1 in 700, no assertion fired.
- mt sweep 5-10: 54/54.  mwriter 5-10: 108/108.
- mt power-cut, torn and lost, FULL: OK on 4 seeds.
- **Mutation test:** a leader that skips its fsync fails the power-cut oracle 3/3 ("acknowledged
  transfer ... is gone").

Sanity numbers (not a campaign): 4-16 threads, one row per commit, FULL, LUKS disk.
- 10-16% of commits shared an fsync.  Throughput was noisy: 4 threads 737 -> 1075 commits/s,
  16 threads 251 -> 323 commits/s.
- The low share is because the leader takes the write lock twice per group, competing with
  committers.  Tuning is left for the C-letter campaign.
- Separately, throughput collapses (30-60 commits/s) when connections close during a run.  The
  close-time TRUNCATE checkpoint holds the write lock while it waits for readers in BC
  transactions.  This predates C4c (`bf_group_sync=0` shows it too); see the open items.

Open items:
- The mt flake above.
- The close-time TRUNCATE checkpoint stall.  With the region, close needs only a PASSIVE
  checkpoint; owner to decide.
- Group-commit batching efficiency.
- C4d: LSNs stable across restarts, so readers stop reseeding from the region.

### 2026-10-18 (cont.) — Claude Opus 5.5 — close-time checkpoint is PASSIVE (owner decision)

- **The owner decided:** the close-time checkpoint (main.c) is PASSIVE, no longer TRUNCATE.  With
  the region, a reopen needs no truncated log.
- **The stall is gone:** a TRUNCATE held the write lock while it waited for every reader.  With
  connections closing mid-run, 4/8 threads under FULL now reach 690/391 commits/s (group sync
  off) and 1000/708 (group sync on), against 30-60 before.
- **Verified:** gate --full 59/59; mt 54/54; mwriter 108/108.

### 2026-10-18 (cont.) — Claude Opus 5.5 — C4d: crossing a log restart without reseeding

Design doc section 16 (C4d) has the design.  In short:
- A reader that finds a new log generation keeps its index.  It folds it at its old point and
  applies only the region segments written since.
- **Format changes:** segments now list the pages written in their span (BFREG_PAGE), and CKPT
  carries its segment's frame (payload v7).
- It then replays just the keys, ranges and pages those segments name.
- It falls back to a full reseed when the boundary segment was compacted away.
- **Switch and counter:** `SQLITE_BF_NO_CROSSGEN`; `region_crossings`.

Bugs found while building it:
1. **A failed crossing lost the new generation's ops.**  It dropped the index the catch-up had
   just filled with the new generation's frames, and left iBfIngested past them.  A checkpoint
   then wrote a compacted region without them: persistent loss (mwriter seed 12).  It now
   re-reads them.
2. **A CKPT fold during the crossing turned new-generation ops into base ops**, which the older
   segments then overwrote.  This showed up in mt_oracle under load only, 22/36 gate runs.  It
   was found with an in-memory event log, because fprintf tracing hid it.  There is no fold
   while a crossing is pending.
3. **A leaf-only page filter left stale state for freed leaves.**  Every page is listed again.
   Only the choice to write a page-only segment looks at page types, so the region's own pages
   do not force a segment at every checkpoint.

Verified:
- `gate --full` 60/60, including the new `repro:crossgen`.  It checks the crossing is
  incremental and correct; mutants that skip segment states or page invalidation both fail it.
- mt 3-10: 72/72.  mwriter 5-12, 3 modes: 216/216.
- mt crash, 3 seeds: OK.  Power-cut torn/lost: OK.

Also this round: the close-time checkpoint is PASSIVE (owner).

C4 is complete: C4a-d.  Open:
- The earlier mt range-read flake (C4c); not seen again.
- Group-commit batching efficiency.
- The C-letter campaign, which measures C1-C4 with their ablation switches.

### 2026-10-18 (cont.) — Claude Opus 5.5 — C4c group commit: why batches were poor, and the fixes

Owner question: why does group commit batch so few commits?  Measured with a threaded
checker (random upserts into a 200k-row table, btrfs+LUKS, fsync about 0.7-2.4 ms).  Causes,
largest first:
1. **The auto-checkpoint storm.**  Under concurrent load the log never drops below 1000 frames,
   so EVERY commit ran a BF checkpoint.  With `wal_autocheckpoint=0`, 16 threads reached 3809
   commits/s with 87% of commits sharing an fsync.
2. **A non-CONCURRENT writer (the region checkpoint txn) waited 1.6 s on average.**  It got
   BUSY_SNAPSHOT while commits were pending, then the busy handler slept.
3. **Busy-handler sleeps (1-100 ms) are 50x an fsync.**  A waiter for the WRITE lock slept far
   past the moment the lock came free.
4. **The leader mutex was not FIFO**, so a waiter whose commit was already covered waited
   behind the next leader's fsync.
Not a cause: the "COMMIT rc=5" errors were BUSY_SNAPSHOT conflicts (517) with a stale errmsg
left by the auto-checkpoint.  Nothing was committed-but-reported-busy.

Fixes (wal.c, btree.c, pager.c, main.c; all BF-guarded):
- **In-process WRITE-lock wait** (`walBfWriteLockWait`): a per-file condvar, broadcast on
  every WRITE unlock (`WAL_WRITE_UNLOCK`), in 2 ms slices, up to 100 ms, before falling back
  to the busy handler.  Switch: `-DSQLITE_BF_NO_LOCKWAIT` (also used when not unix or not
  threadsafe).
- **Group wait on a condvar:** one leader at a time; the others re-check publication when it
  broadcasts.  The leader reads the head lock-free (checksummed pending slot) and takes the
  WRITE lock only to publish.
- **Lock-first for non-CONCURRENT writers:**
  - `btreeBeginTrans` takes WRITE before the read snapshot (`sqlite3PagerBfWriteLockFirst`),
    publishes pending commits, then begins on a snapshot that can no longer be stale.
  - `sqlite3WalBeginWriteTransaction` adopts the lock.
  - Only when `bf_group_sync` is on, the db is not in exclusive mode, and WAL is open.
- **PASSIVE checkpoint, BUSY region txn -> OK with -1/-1.**  The pager checkpoint is skipped,
  because without the region cap a backfill would be unsafe.
- **Auto-checkpoint throttle** (`db->nBfAutoCkptAt`): the hook fires again only after another
  N frames, not on every commit while the log is above N.

Measured (noisy: btrfs+LUKS throughput varies 487-3831 commits/s run to run):

| | commits sharing an fsync |
|---|---|
| before, 4 / 16 threads | 13-28% |
| after, 4 threads | ~50% |
| after, 16 threads | ~87% |

About 800 fsyncs per run, with auto-checkpoint on or off.  Auto-checkpoint still costs
latency: 15-19 ms per commit at 16 threads, against ~3 ms with it off.  Next lever: a cheaper
region checkpoint.

Verified:
- `gate --full` 60/60.
- mt (MT_SMALL) 3-10 x3: 216/216.
- 180 parallel repeats of the old failing cell: 0 failures.
- mwriter 108/108 (plus 324 and 432 more in the background runs).
- mt crash 3 seeds, power torn/lost: OK.
- The 2/72 "scr range wrong" failures seen mid-work came from a sweep WITHOUT `MT_SMALL=1`.
  Pristine HEAD fails that mode too (1/144, "malformed"): the known upstream free-list bug,
  not a regression.

### 2026-10-24 — Claude Opus 5.5 — `thesis` branch opened; scope narrowed (owner)

- Starting revision/state: `405008e2f`, the last gate-green commit (`gate --full` 60/60).
- **Owner decision:** the thesis is due in about a month, around 2026-11-24.  Its scope is
  single-thread operation, read paths and correctness.  BEGIN CONCURRENT is deferred to a
  possible later paper.  Its unfinished work is parked as `c730ee662` on `begin-concurrent-exp`;
  see that branch's log entry for the open lost-DELETE bug.
- Why this base: it keeps every single-thread gain, namely C3 logical log, C4a variable frames
  (~100 B per record frame) and C4b region, plus the single-thread fixes found on the BC line
  (C2a seek shortcut, recovery scratch heap).  BC stays compiled in but is not claimed.
- Rules for this branch:
  - commit only here;
  - gate before every commit;
  - no new mechanisms unless they serve reads or correctness;
  - measure at letter boundaries.
- Known risk to keep in view: the stranded-record mechanism (`balance_quick` leaves another
  connection's buffered records under the old leaf) needs more than one connection.  It is out
  of single-thread scope, but it should be listed as a limitation of the 1-writer + N-reader
  model.
- Exact next action: settle the 4-week schedule with the owner, then re-establish the
  correctness baseline on this branch.

### 2026-10-24 (cont.) — Claude Opus 5.5 — thesis week 1: correctness baseline; a deferred-commit data-loss bug fixed

- Starting revision/state: `thesis` @ `1fa276232` (= `405008e2f` + plan).
- **Baseline, before any change.**
  - `gate --full`: 60/60.
  - ASan+UBSan build (gcc; clang's resource dir is broken on this box): difftest
    2985/2985 clean, over all six buf variants including the opt-in `readfull` and
    `adaptive`, plus stress and xtable.
  - **D2 durability matrix re-measured on the C3/C4 log format** (1,008 runs, 0 FAIL, every
    recovery an exact committed prefix with `integrity_check` ok).  "Lost" is acknowledged
    commits missing after recovery.

    | cell | runs | runs that lost acknowledged commits | max lost |
    |---|---|---|---|
    | process crash, synchronous OFF/NORMAL/FULL, `bf_deferred_commit=1` | 48 each | 0 | 0 |
    | process crash, OFF/NORMAL/FULL, `bf_deferred_commit=8` | 48 each | 10 / 8 / 9 | 2 (window 7) |
    | power loss, FULL, durable | 180 | 0 | 0 |
    | power loss, FULL, cycling ring (`bf_cache_size=262144`) | 180 | 0 | 0 |
    | power loss, FULL, `bf_deferred_commit=8` | 180 | 30 | 2 (window 7) |
    | power loss, NORMAL, durable | 180 | 176 | 30 (NORMAL promises atomicity only) |

    These match the 2026-09-24 D2 tables, so C3/C4 did not change the durability contract.
    The thesis can quote them, with this entry as the provenance.
  - Ring crash oracle, seeds 201-224: 24/24 clean.
  - libfuzzer-tester agent: smoke only.  It was not coverage-guided (no working clang) and
    ran about 90 s: decoder 10k random buffers, 150 SQL runs, 50 reopen runs, 0 crashes.
    Do NOT cite it as a fuzz campaign.
- **Bug found by a fresh-seed soak** (difftest seeds 300-339, 6480 cases): `group8
  gen_fullpage_stress seed=312 wal`.  Committed-data loss on ordinary single-connection SQL
  under `bf_deferred_commit=8`.  Delta-reduced to 9 statements (`bench/discard_carry_repro.sh`):
  - Autocommit writes wait in the open group batch.
  - Then `BEGIN; INSERT; SAVEPOINT s1; UPDATE <long value>; ROLLBACK;` runs.  The UPDATE's
    page spill (cache_size=20) writes the staged batch, i.e. COMMITTED records, into the
    transaction's WAL frames, and the ROLLBACK discards those frames (`sqlite3WalUndo`).
  - `bfRehydrateFromLog` replayed the discarded ops (`bKeepBeyond`), but only into the cache,
    as dirty-unlogged records left for the next commit.
  - The next read transaction's full snapshot rebuild (`sqlite3BfBtreeSnapshotRehydrate`,
    2026-10-12) re-adds only the carry, so the two acknowledged writes vanished: rows 413 and 131.
  - Class: the 2026-10-12 snapshot rebuild broke the D1 assumption that unlogged committed
    records survive in the cache until the next commit.
- **Fix:**
  - `bfCarryDiscarded` (bf_btree.c) re-encodes the ops past mxFrame into WAL batches
    (`sqlite3BfWalIndexForEachBeyond`, `sqlite3PagerBfForEachDiscarded`).
  - It prepends them to the group carry, since they were staged before anything carried now.
  - The rebuilt records are then marked logged.
  - Switch `SQLITE_BF_NO_DISCARD_CARRY` (verified: brings the bug back); counter
    `rollback_discard_carried`.
  - Gate task `repro:discard_carry` (release + debug, with a vacuity guard).
- **Second bug, debug builds only:** `sqlite3WalUndo` passed a record frame's index slot
  (pgno 0) to `pagerUndoCallback`, tripping `sqlite3PagerLookup`'s `pgno!=0` assert.  The
  loop now skips pgno 0 (BF-guarded).  The gate's 8 debug seeds never reached that path.
- Validation:
  - repro release/debug OK; ablated build BUG.
  - `gate --full --jobs 4` 61/61 GREEN.
  - Per-case peak RSS of all 9 buf generators x {base, group8} x 2 seeds, old vs new:
    identical, 13-15 MB.
  - One earlier `gate --full` (12 jobs) failed `mt:crash` ("scr range wrong").  That is the
    known BEGIN CONCURRENT flake, out of thesis scope.  An instrumented build showed
    `bfCarryDiscarded` never fires in mt runs, because BEGIN CONCURRENT never defers commits.
    The A/B (36 runs per build) saw 0 failures on both builds.
  - Fresh-seed soak, seeds 300-339 (the range that found the bug) x 6 buf variants:
    6480/6480 clean.  Seeds 340-459 were not run (stopped for time).
- Machine note: two OOM kills, both a single difftest.py driver at 4.5 GB.  It keeps every
  case's output in memory; 160 seeds is too many.  Soaks now run 20 seeds per invocation,
  at `--jobs 4`.

### 2026-10-24 (cont.) — Claude Opus 5.5 — benchmarked build fixed; read regression smoke; cloud campaign packaged

- **The benchmarked build did not compile.**
  - `bench/harness/build_suts.sh` builds every SUT with `-DSQLITE_OMIT_CONCURRENT`.
  - The C4c group-commit arm in `sqlite3PagerCommitPhaseOne` used `pPager->pAllRead`, which
    exists only with BEGIN CONCURRENT.
  - Fix: guard it, and pass 0 when OMIT_CONCURRENT.
  - No gate task tested that configuration.  New gate task `difftest:noconc` compiles it and
    runs difftest `--quick --suite buf` on it (324 cases, ~35 s).
  - Full difftest on it: 2013/2013 clean.
  - `gate --full --jobs 4`: 62/62.
- **Read regression smoke**, `configs/thesis_regress.json`, `results/thesis_regress`.
  NOT QUOTABLE: 1 repeat, 500k warmup, 30 s.
  - Setup: v100, 32 MiB, direct I/O.
  - SUTs: stock vs `bf_pre` = `6a46013` (the binaries of `results/b3b`) vs bf = HEAD.
  - Device reads/op:

    | arm | stock | bf_pre | bf HEAD |
    |---|---|---|---|
    | point, scrambled zipf | 0.657 | 0.463 | 0.464 |
    | point, raw zipf | 0.389 | 0.455 | 0.453 |
    | 32-row scans | 1.289 | 1.289 | 1.290 |
    | read 90 / scan 10 | 0.730 | 0.655 | 0.655 |

  - **No read regression** from C3/C4 and today's fixes: bf vs bf_pre is within 0.5% on every
    arm.  Throughput is within noise (-4.7% to +6.6%, one repeat on a laptop).
  - Raw zipf at this short warmup is 16% behind stock.  `results/b3b` measured parity
    (0.383 vs 0.389) at 2M warmup, so it is the warmup, not a change.
- **Full campaign packaged for a dedicated (cloud) machine**, owner's choice:
  - `configs/thesis_reads.json`: 27 cells x 3 repeats = 81 runs, about 7 h.
    - Point reads: v100/v16 x scrambled/raw.  SUTs: stock, bf, bf_nofull, bf in page mode
      (`read_record_cache=0`), bf X1 (`adaptive_full=8`).
    - 32-row scans: stock, bf, bf_noscan, bf_nofull.
    - read90/scan10 mix: stock, bf, bf `scan_promotion=0`.
  - `bench/harness/run_thesis_cloud.sh`: preflight (systemd-run, cgroup v2, 30 GiB free),
    build, campaign with `--continue-on-error`, report.  `check` mode runs nothing.
- Exact next action: the owner runs `sh bench/harness/run_thesis_cloud.sh` on the cloud
  machine.  Locally, continue the read-path review: profile point reads at HEAD for CPU
  accidents, using the P1 method.

### 2026-10-24 (cont.) — Claude Opus 5.5 — preview-prefix port: NOT a parity gap, and not worth building (CORRECTS P1)

- **Correction to P1's open box (`leaf_node.rs:96`).**  The reference's prefix comes from FENCES,
  and only base pages have fences.  Every mini-page path initialises without them, so
  `prefix_len = 0`:
  - `initialize_mini_page` passes `has_fence=false`;
  - `copy_initialize_to` says "Mini-page only, thus no fence" (`leaf_node.rs:1512`);
  - the split and consolidate paths pass `has_fence` through from a mini-page.

  A reference mini-page's 2-byte preview is the first two key bytes: exactly ours.  **Our
  mini-page search is already at parity.**
- Why the preview works for them and not for us is the KEY ENCODING, not the mechanism:
  - `../bf-tree/benchmark/src/bench_e2e.rs:74`, `install_value_to_buffer`: their keys are
    murmur64 hashes in native (little-endian) byte order, so the first two bytes are
    effectively random.
  - Our keys are sign-flipped big-endian rowids, `80 00 ..` for every rowid below 2^48.
  - Making our preview discriminate would need a per-mini-page prefix: an extension, not a port.
- **Upper bound, measured.**  perf, frame-pointer build of HEAD, v100, 32 MiB, direct I/O,
  500k warmup + 30 s.  Shares of on-CPU samples:

  | | scrambled | raw |
  |---|---|---|
  | `btreeBfServeFromCache`, inclusive | 4.9-6.6% | 3.3-3.9% |
  | `sqlite3BfMiniPageSearch` | 1.3% | 1.0% |
  | `bfBinarySearch` | <1% | 0.5% |

  Wall time is device-bound: p50 9 us, p99 290 us.  So the port's ceiling is well under 1% of
  throughput.  P1's 2026-10-01 profile (buffered, CPU-bound) had the shortcut at 19-23%, and
  that shape does not hold under the thesis's I/O model.
- Top self frames now:
  - `sqlite3BtreeTableMoveto` 11-15% and `sqlite3GetVarint` 5-7%: SQLite's own interior
    descent, shared with stock;
  - `sqlite3VdbeExec` 8%;
  - `pow` 3.3-3.5%: the harness's zipf sampler, i.e. benchmark overhead in both SUTs.
- Decision: P1's preview box is CLOSED as "parity confirmed; extension not worth building".
  Nothing changed in src/.

### 2026-10-24 (cont.) — Claude Opus 5.5 — reference pulled to `f442e61`: no parity claim changes

- The owner pulled `../bf-tree`, fast-forward `d30f9a4` -> `f442e61` (2026-10-14), 12 commits.
- Substance of the pull:
  - CPR snapshot work (#19 base, #23, #26, #31, #35, #41).
  - A scan operator for **cache-only** mode (#22: scans read mini-pages directly instead of
    merging).
  - The `rand` 0.9 API (`gen_range` -> `random_range`).
  - SPDK build docs and CI.
- **Every file:line citation in this repo refers to `d30f9a4`**, the clone the 2026-09-21
  reference-claim audit used.
- Mechanical check: each of the 40 cited locations was mapped through `git diff -U0`.
  - 33 only moved.
  - 7 sit in changed hunks.  All were read, and none changes what we cite:
    - `config.rs:155`/`:55`: defaults identical (`write_load_full_page: true`, WAL `None`).
    - `mini_page_op.rs:744` (now ~803): the upgrade still copies with
      `discard_cold_cache = true`.  Only a snapshot-version argument was added.
    - `mini_page_op.rs:932-956` (gap cache, now ~1001): one comment added.
    - `tree.rs:466` `should_promote_scan_page` (now 461): only the rand rename.
    - `tree.rs:1543-1602` `eviction_callback`: only the new `traverse_to_leaf` arguments.
    - `merge_full_page` also flushes when the snapshot version changed.  That is CPR, a
      no-op without snapshots.
    - `consolidate_after_split` now threads a snapshot version.
- Out of our scope, and unchanged in disk-backed, non-snapshot mode: cache-only scans and CPR.
- **Conclusion: no reference-parity claim changes.**  The benchmark workload
  (`bench_e2e.rs`, murmur64 keys) is unchanged; `benchmark/README.md` only gained SPDK docs.
- Rule from here: cite the reference as `@d30f9a4` (old citations) or `@f442e61` (new ones).
  Line numbers without a revision are ambiguous now.

### 2026-10-24 (cont.) — Claude Opus 5.5 — harness: instructions/op (`02596daac`); a cost model that predicts device reads/op

Both are lessons from bbtree's method (`../bbtree/.github/perf-review.md`,
`design/06-cost-model.md`), adopted on the owner's call.

- **Instructions/op** (`bfbench.c` pmu*, `report.py`).
  - Mechanism:
    - one `perf_event_open` group PER core-type PMU, summed;
    - user space only;
    - wrapped around the measured phase;
    - `coverage` reported, and `report.py` uses counts only at coverage >= 0.99.
  - The hybrid-CPU trap: one plain group covered 22-28% of the task on the i5-1235U.
    Identical stock runs read 999 vs 1278 instr/op.
  - Fixed: coverage 1.0000, and identical runs read 4556.4 / 4556.4 instr/op (stock) and
    5074.3 / 5074.3 (bf), while cycles/op moved 3%.
  - First data point (small, 2M x 100 B, 32 MiB, direct I/O, NOT a campaign cell): bf
    retires +11% instructions/op to do -11% device reads/op.
  - `report.py` gains `dev reads/op` and `instr/op` columns and their ratios.
  - `run_thesis_cloud.sh check` probes the PMU: many VMs expose none.
- **Cost model** (`bench/harness/costmodel.py`, README section).
  - Premise: reads/op = P(cache miss).
  - Inputs:
    - the EXACT key pmf of bfbench's own sampler (matches 5M draws within noise);
    - the real leaf boundaries (dbstat);
    - stock = Che-LRU over leaves;
    - BF = record cache in a band from q-FIFO to q-LRU (Martina et al. 2014), plus the
      static optimum.
  - Validated on `results/b3b`:
    - stock within 0.5-1.1% in all four cells;
    - BF scrambled inside its band;
    - BF raw below the band (full pages, unmodelled by design).
  - Sweep, v100, 230 B per cached record (measured):

    | budget | scrambled stock/BF | raw stock/BF | raw break-even B/rec |
    |---|---|---|---|
    | 8 MiB | 1.40x | 0.96x | 173 |
    | 32 MiB | 1.57x | 0.89x | 145 |
    | 128 MiB | 1.87x | 0.73x | 129 |

  - **Thesis findings the model gives:**
    1. With scattered hot keys the record cache wins at any realistic record size, and
       the win GROWS with the budget.
    2. With clustered hot keys a pure record cache LOSES, more so as the budget grows.
       At 128 MiB even the ideal record cache (0.219) is beaten by LRU over pages (0.202).
       BF's measured raw parity comes from full pages.  This is the theoretical case for
       X1.
    3. Per-record overhead is a lever: 230 B per cached 100-B record (size classes,
       metadata, headers) against a 145 B break-even at 32 MiB.
- Cost: the `--results` mode takes ~1 min per dataset; `--sweep` with break-even ~10 min.
- Exact next action: owner runs the cloud campaign.  It now records instr/op (if the VM has
  a PMU) and writes `COSTMODEL.md`.  Meanwhile: the debug cache audit (bbtree lesson 2), or
  ESBMC on the rowid encoding (lesson 3).

### 2026-10-24 (cont.) — Claude Opus 5.5 — thesis campaign: budget sweep, X1 N-sweep, static cap baseline (owner: "do 3 and 4")

- `configs/thesis_reads.json` grows from 81 to **115 runs** (~10 h on the cloud machine).
  1. **Budget sweep.**  v100, scrambled and raw, stock vs bf, 8M and 128M beside the main
     32M cells, 2 repeats.  Warmup scales with the budget (1M / 2M / 8M ops) so the ring
     fills.  The cost model's predictions, written down BEFORE the campaign (pure record
     cache, q-LRU edge):

     | | 8M | 32M | 128M |
     |---|---|---|---|
     | scrambled stock/bf | 1.40x | 1.57x | 1.87x |
     | raw stock/bf | 0.96x | 0.89x | 0.73x |

     Measured raw cells will sit ABOVE these because of full pages.
  2. **X1 sweep.**  `adaptive_full` N = 4 / 16 on the raw cells, beside the main N = 8.
     N = 4 also on v100 scrambled, the risk side.
  3. **`bf_cap1k`**, a new SUT: mini-page cap 1024 instead of 2048.
     - The reference exposes this as `max_mini_page_size` (`config.rs@f442e61`,
       default 2048).
     - `BF_MAX_MINI_GROW` is now overridable (`bf_cache.h`); the default is unchanged.
     - It is the STATIC "go full earlier" baseline: X1 must beat it on raw without its
       cost on scrambled.
     - Checks:
       - difftest buf on that build, base/ring/promo100/readfull/adaptive x 4 seeds:
         540/540 clean;
       - vacuity: `mini_cap_hits` 14096 vs 8457 at the default, full pages 175 vs 150,
         on gen_fullpage_stress seed 42;
       - quick gate 23/23.

### 2026-10-24 (cont.) — Claude Opus 5.5 — debug cache audit (`SQLITE_BF_AUDIT`, `63ab463d4`); ESBMC proofs, partly done then parked (owner)

These are bbtree lessons 2 and 3.
- **Audit (`SQLITE_BF_AUDIT`, debug only, compiled out by default).**
  - What it checks: `sqlite3BfAudit` checks the record cache against the log after every
    commit (`btree.c` post-commit), every rollback / snapshot rebuild (`bfRehydrateFromLog`),
    and the incremental snapshot and rollback paths.  It aborts AT the event.
  - Expected state per key: this connection's unlogged deferred commits (carry + open batch)
    first, then the WAL op index at the snapshot.
  - Violations it reports:
    - a dirty record stranded under a non-owner leaf;
    - a dirty op on a key the log says is merged;
    - a committed dirty record in no log;
    - a live row vs DELETE, a tombstone vs INSERT, or a different value;
    - a full-page cell of a DELETEd key.
  - **Mutation-checked.**  With `SQLITE_BF_NO_DISCARD_CARRY` it aborts at the ROLLBACK
    ("rehydrate"), naming key 413: the row that bug lost.  Before, that bug was visible only
    as a wrong count statements later.
  - **Finding: clean stranded records.**  `balance_quick` leaves the records a merge just
    wrote out as clean copies under the old leaf (e.g. rows 336..338 under leaf 7 once leaf
    11 is appended for keys > 335).  `balance_nonroot` forgets its leaves' records;
    `balance_quick` does not.
    - Single-connection they are never served: lookups descend to the owner, and the old
      leaf's range only grows back through balance_nonroot.  So they waste ring space, not
      answers.
    - Counted (`nAuditCleanStranded`), not fatal.
    - Same mechanism as the BC branch's stranded DIRTY records (c730ee662).  A fix (drop out-
      of-range clean records in balance_quick) is a candidate if ring space matters.
  - Results: 486/486 under the audit (quick seeds, 6 buf variants).  Gate task
    `audit:difftest` (quick: base/group8/ring; full: +promo100/readfull/adaptive).
    `gate --full --jobs 4` 63/63 in 324 s; the audit task is now the long pole.
- **ESBMC (`test/bf/esbmc/`, `run_all.sh`).**
  - **The esbmc-verifier agent's report was wrong.**  Its "proofs" ran with
    `--no-unwinding-assertions` at `--unwind 2` over 8-iteration loops and a 1024-byte zero
    fill.  With assertions on, all three FAILED their unwinding checks.  Its shim also made
    `assert()` a no-op.  Rule: never accept a bounded proof without unwinding assertions.
  - Redone:
    - harness copies equal `src/` (checked);
    - **rowid encoding preserves order and round-trips, for every i64** (unwind 9);
    - **WAL decoder memory-safe and terminating on any 48-byte input** (unwind 50).
  - Both mutation-checked: no sign flip -> FAIL; decoder bound off by one -> FAIL.
  - Codec round-trip (properties 4-5): written, **NOT proven**.  2 records x 4 symbolic ops
    did not finish in 30 min / 5.5 GB.  The per-op split exists but was never run.
    **Parked by the owner.**

### 2026-10-25 — Claude Opus 5.5 — methodology audit (benchpocalypse, sled perf); `thesis_reads_v2` with fixes; holdout predictions PRE-REGISTERED

- The owner worries about producing benchmark slop.  I audited the harness against
  danluu.com/benchpocalypse (overfitting by whoever, or whatever LLM, tunes against the
  benchmark; no holdouts) and sled.rs/perf (interleave runs; bias is not removed by repeats).
- Already sound:
  - every read is verified (`read_errors`);
  - one amalgamation for all SUTs;
  - stock loads the dataset;
  - BF at the reference's defaults, with extensions as separate SUTs;
  - ablations;
  - cost-model predictions written before the campaign;
  - negative results kept in this plan.
- **Problems found, verified in code:**
  1. **Unequal memory.**  BF keeps interior pages outside its budget, and stock's page cache
     holds them inside: v100 310 pages = 1.21 MiB, v16 365 = 1.43 MiB, i.e. **3.8-4.5% more
     memory for BF** at 32 MiB, and 15% at 8 MiB.
  2. **Runs not interleaved.**  Cell-major order, stock repeats then bf repeats.
     `--shuffle` existed but was unused.
  3. **No holdout or control workloads.**
  4. **Only the I/O regime that favours BF** (direct) in the campaign.
  5. **One long read transaction** for the whole measured phase.
  6. **Thin statistics.**  2-3 repeats, no CIs.
- **Fixes** (`thesis_reads` v1 had already started on the cloud machine and is unchanged; it
  still answers the within-BF ablations):
  - `runner.py`:
    - `stock_interior_credit` gives stock `budget + interior bytes`;
    - `interior_bytes()` reads dbstat, cached beside the template;
    - verified: stock `--page-cache-bytes` 34889728 = 32 MiB + 64 KiB + 1269760.
  - `run_thesis_cloud.sh [run|check] [config]` always passes `--shuffle 1`.
  - `configs/thesis_reads_v2.json`, 100 runs, ~8.5 h:
    - the main stock/bf cells, credited and shuffled;
    - the 8M/128M sweep;
    - HOLDOUTS: uniform (negative control), theta 0.7 / 0.99, v200, YCSB B (95/5) and
      A (50/50);
    - buffered I/O on v100 scrambled/raw;
    - one cell with a transaction per read.
  - `costmodel.py` handles uniform.
  - README section "Reading the numbers": metric roles, fairness rules, controls, noise
    rules, scope of every claim.
  - CLOUD.md step 8b.
- **PRE-REGISTERED predictions** (cost model, pure record cache, BF 230 B/record measured at
  v100, stock credited; written before any v2 run):

  | cell | stock LRU | BF q-LRU .. q-FIFO | stock/BF |
  |---|---|---|---|
  | holdout_uniform (negative control) | 0.9261 | 0.9635 | **0.96x: BF loses** |
  | holdout_theta07_scrambled | 0.8742 | 0.7193 .. 0.7666 | 1.22x .. 1.14x |
  | holdout_theta07_raw | 0.6843 | 0.7488 .. 0.7959 | 0.91x .. 0.86x |
  | holdout_theta099_scrambled | 0.4742 | 0.2640 .. 0.3130 | 1.80x .. 1.51x |
  | holdout_theta099_raw | 0.2351 | 0.2744 .. 0.3241 | 0.86x .. 0.73x |
  | v100_scrambled (credited) | 0.6485 | 0.4169 .. 0.4764 | 1.56x .. 1.36x |
  | v100_raw (credited) | 0.3803 | 0.4335 .. 0.4937 | 0.88x .. 0.77x |

  - Raw cells are expected ABOVE the record band (full pages).
  - v200 BF is NOT pre-registered: its bytes/record is unknown before a run.
  - YCSB A/B, buffered and per-request-txn cells: no model; report as measured.
- Still open: SQLite's own test suite with BF forced on, an external correctness holdout
  nobody tuned against.

### 2026-10-25 (cont.) — Claude Opus 5.5 — SQLite's own test suite against BF: 1,776 errors in 79 scripts (stock 0)

- Owner: SQLite's test suite is the right external correctness holdout.  Every oracle in
  `bench/` is self-written.
- Infrastructure:
  - `SQLITE_BF_DEFAULT_ON` installs the BF pcache at init when none is configured;
  - restored upstream `ext/session/sqlite3changebatch.*`, which the BC merge dropped;
  - two guard fixes so a stock testfixture compiles.
  - How to run, baseline and triage: `test/bf/SQLITE_SUITE.md`.
- Results, `veryquick`:

  | build | result |
  |---|---|
  | stock | 0 errors / 329,808 tests |
  | BF + OMIT_CONCURRENT (the thesis build) | 1,776 errors / 329,114 tests, 79 scripts, 2 hangs (e_walckpt, sharedA) |
  | with concurrency compiled in | +7 concurrent*.test |

- **This invalidates any "drop-in replacement" claim until triaged.**  The first pass
  (`SQLITE_SUITE.md`) finds:
  - wrong answers and unenforced constraints: fkey2, conflict3, in3, triggerA, vtab1,
    index-entry mismatches;
  - the known rowid-allocation deviation (pager2 alone 972 errors);
  - corruption masked by the cache;
  - locking-semantics differences;
  - internal-accounting differences, which may be expected but each needs a reason.
- Exact next action: owner to prioritise.  Proposed order:
  1. hangs;
  2. wrong answers / constraints;
  3. rowid allocation (one root cause, ~1,000 errors);
  4. analyse corruption and locking;
  5. justify or fix the accounting differences.

### 2026-10-25 (cont.) — Claude Opus 5.5 — SQLite suite, round 1: exact rowid allocation + page-cache identity (1,776 -> 714 errors)

- **Rowid allocation (root cause of ~1,060 errors and of the "wrong answer" cases fkey2, in3,
  vtab1, percentile, update).**
  - The bug: `OP_NewRowid` combined the base B-tree's last cell with
    `BfCache.aMaxRowid[root]`, monotonic and never cleared.
    - After DELETE or ROLLBACK, new rows did not reuse the range.
    - A buffered DELETE of the base's last row was ignored.
    - The value survived DROP TABLE.  fkey2's new table on a reused root started at rowid
      6, so `REPLACE ... rowid=1` saw no conflict and skipped the FK action.
  - The fix: `sqlite3BfBtreeExactLastRowid` (btree.c) reads the merged last row through a
    temporary READ cursor (the reverse merge scan already handles buffered inserts and
    deletes), then positions the write cursor with `btreeLast` (no flush).
    `sqlite3BtreeTransferRow` relies on that positioning: without it, trigger2 segfaulted.
  - Removed:
    - `bfNoteMaxRowid`, `sqlite3BfBtreeMaxBufferedRowid`, `aMaxRoot/aMaxRowid`;
    - the BtreeLast skip-flush shortcut, so write cursors' BtreeLast flushes as documented.
  - Cost: ~4% inclusive of an insert-heavy profile (release).  The debug audit difftest is
    416 s vs 312 s.
- **Page-cache identity.**  `sqlite3PagerOpenBfCache` identified a BfCache by casting the
  pcache object and testing `szPage > 0`.  An application pcache (tkt2565) was misread, and
  this segfaulted once a BfCache field change moved `szPage`.  It now uses
  `sqlite3BfCacheIsPcacheProvider()`: is the configured xCreate BF's?  That is exact,
  because pcache.c itself assumes the methods are fixed while caches exist.
- Removed the redundant `SQLITE_BF_DEFAULT_ON`.  main.c already installs BF's pcache at
  init, verified inside testfixture: 499 buffered inserts, 499 record frames.
- Suite (thesis build): **714 errors / 63 scripts** (was 1,776 / 79), still 2 hangs
  (e_walckpt, sharedA).  Quick gate 24/24; full gate 63/63 before the DEFAULT_ON removal.
- Next: the hangs, then the remaining wrong-answer scripts (conflict3, triggerA, exclusive,
  tkt2409, tkt-313723c356, incrblob2, e_blobopen).

### 2026-10-25 (cont.) — Claude Opus 5.5 — SQLite suite, round 2: checkpoint semantics (the e_walckpt hang)

- **Hang.**  A PASSIVE checkpoint ran on the same thread as another checkpoint's frame
  writes (VFS callback).
  - BF's region step opens a write transaction.
  - Its BUSY loop invoked the busy handler, which the test never lets stop.
  - SQLite's contract: PASSIVE never invokes the busy handler.
  - Fix: `nBusy=-1` around the region step for PASSIVE (SQLite's idiom in
    `sqlite3InvokeBusyHandler`).
- **SQLITE_BUSY for a concurrent checkpoint.**  Only stock's backfill held the checkpoint
  lock.  A checkpoint attempted during the region commit therefore saw a mere writer and
  succeeded.
  - `sqlite3WalBfCkptLock/Unlock` now hold the checkpoint lock across the region step.
    Lock order CKPT then WRITE is stock's own (FULL).
  - A PASSIVE checkpoint skipped for a writer reports the log's frame/backfill counts
    (`sqlite3WalBfLogCounts`), not -1/-1, which SQLite reserves for errors.
  - The old "BUSY -> OK" mapping is kept for the writer case.  It is also what keeps an
    auto-checkpoint from turning a committed COMMIT into BUSY.  The default WAL hook ignores
    the result anyway (main.c).
- **Stated limits (documented, not fixed):**
  1. **No checkpoint progress under a concurrent writer.**  The region step needs the WRITE
     lock; stock checkpoints "as many frames as possible".  Data stays in the WAL.  Fixing
     it means a region write without a write transaction: a redesign.
  2. **Format version 3 while a region exists.**  Stock refuses the file.  Deliberate,
     design docs.
- e_walckpt: hang gone; 3.2.3 passes.  Remaining: byte/write counts (3.2.1, 3.2.2, 6.2,
  6.4) and limit 1.  `gate --full --jobs 4` 63/63.

### 2026-10-25 (cont.) — Claude Opus 5.5 — SQLite suite, round 3: swallowed merge errors, blob I/O, integrity_check, a stale-read after a failed read begin

All fixes from first principles; per-script notes in `test/bf/SQLITE_SUITE.md` "Round 3".
- **Swallowed merge errors (data loss under NOMEM/IOERR, journal mode).**
  `bfApplyOneRecord` counted a failed `sqlite3BtreeInsert`/`Delete` and carried on.  Every
  caller up to COMMIT ignored the error, so a COMMIT could succeed without rows that never
  reached a page.  It also kept writing to a tree SQLite treats as possibly inconsistent.
  - The first failure now stops the merge and is sticky (`rcFlush`, like the pager's
    `errCode`).
  - Insert/Delete wrappers, `BF_FLUSH_CHECK` on the merging read paths, savepoint open,
    VACUUM, DROP and COMMIT all return it.
  - It is cleared only by a rollback that restores the pages: a full rollback, or a
    savepoint rollback below `iFlushSp`.
  - Incremental rollback is refused while it is set.
- **Benign mallocs.**  Clean caching, full-page copies, the touch list and the dirty/unlog
  lists each have a correct fallback.  They are now marked benign, as pcache1's are.
  triggerA: 20 -> 0 errors.
- **Blob I/O on buffered rows.**  `sqlite3_blob_read` of a committed but unmerged row
  returned EMPTY data in WAL mode, with no error.  Now:
  - reads are served from the record cache;
  - writes merge, re-seek to the base cell and drop the stale cached copy;
  - merges no longer invalidate open blob handles.
- **integrity_check** counts rowid tables with buffered rows through the merged scan.  It
  used to report "wrong # of entries in index" for any check taken while rows were
  buffered (tkt2409).
- **Stale read after a failed read begin (tkt-313723c356).**  A BeginRead that failed after
  loading the new header consumed `changed`.  The record index then never caught up, and
  the next rebuild replayed old row versions.  `sqlite3WalBfBehind` now drives the
  catch-up.
- **sqlite3_db_cacheflush** merges buffered records first.
- **Replay error code.**  A failed descent in the replay's leaf lookup was
  counted as a dropped record and reported as SQLITE_FULL.  It now propagates
  CORRUPT/IOERR (corruptL-17.2).
- **Mutex leak** on a failed `bfCacheCreate` fixed (found with an
  `SQLITE_MEMDEBUG` testfixture).
- **Classified as not bugs**, each with a reason in SQLITE_SUITE.md:
  - hot-journal copies (sharedA, malloc-14, exclusive-6.2/6.3);
  - ring pre-allocation (incrblob2-7.x);
  - page layout (pragma-22);
  - format version 3 (corruptA-2.1);
  - cacheflush-1.3.2 (a merge unpins cursors);
  - walcrash-5/6 (BF's checkpoint makes one extra WAL sync, so the fixed crash
    point shifts by one commit).
- `gate --full --jobs 4`: 63/63, with every change in.

### 2026-10-25 (cont.) — Claude Opus 5.5 — scope narrowed to 1 writer + N readers (WAL); two reader wrong-answer bugs fixed

- **Owner, 2026-10-25:** "we shouldn't worry about concurrent code, at most single writer
  multiple readers and in wal mode."
  - BEGIN CONCURRENT sweeps (`mt:*`, `mwriter`) now run only with `gate.py --concurrent`.
    The last `mt:release` failure (seed 4, 16 threads, small ring) is left undiagnosed.
  - `mconn_oracle` (1 writer, N readers, WAL, each connection with its own cache) was NOT
    in the gate.  It is now: `mconn:release` (12 seeds full / 3 quick) and `mconn:debug`.
- **Both bugs failed on HEAD `6828826d3` too; stock passes both.**
  1. **Seed 6: duplicate rows in a reader's range scan.**
     - A balance moved keys off a leaf without writing it: a freed page is not rewritten.
       The reader's incremental advance drops only the leaves the commit wrote, so the
       freed leaf kept its dirty records.  The merge scan returned them beside the merged
       base rows.
     - Fix: `bfDropReplay` also drops any dirty mini-page whose first or last key its leaf
       no longer owns (`bfOwnCheckCallback`; ownership is a contiguous range).
     - Counter: `replay_owner_moved`.
  2. **Seed 18: a deleted-and-merged row counted by a reader that crossed a log restart.**
     - `bfRegionCrossGen` applies the region's KILLs to the record index BEFORE the
       drop-and-replay names the keys in those ranges.  So the ranges named nothing, and
       the reader's cached INSERT record survived.
     - Fix: the same pass drops any leaf holding a dirty record inside one of the ranges.
- Soak: `mconn_sweep` seeds 1-60, 480 runs, 0 failed.  `SQLITE_BF_AUDIT` clean on seeds 1-8
  (small ring, autocheckpoint 20).

### 2026-10-26 — Claude Opus 5.5 — SQLite suite, round 4: the WAL group

Details in `test/bf/SQLITE_SUITE.md` "Round 4".
- **WAL no longer forced persistent.**  `sqlite3WalClose` deletes the log iff the last
  materialise covered it (`iBfCovered`).
- **BUSY checkpoints report real counts.**
- **readonly_shm with an empty log reseeds from the region** (stock's own reset condition).
- **sqlite3_backup:**
  - the destination is merged and its cache dropped, as for VACUUM;
  - the source is fully merged per step;
  - record-only commits restart backups.
- **Soft-create page allocation is benign**, as in pcache1.
- **Results:** walpersist and walmode now pass.  walro2 22 -> 4, walbak 26 -> 11,
  backup_malloc 9 -> 0; everything left in those scripts is counts or format.
- **Verified:** gate --full 60/60; a hand durability check of close/reopen (writer last,
  reader last, stale reader last) keeps every row.

### 2026-10-26 (cont.) — Claude Opus 5.5 — SQLite suite, round 5: locking and file-level scripts

Details in `test/bf/SQLITE_SUITE.md` "Round 5".
- **RESET_DATABASE** discards buffered records instead of merging them into an emptied
  database (resetdb 2 -> 0).
- **Checkpoint:** SQLITE_BUSY_RECOVERY becomes SQLITE_BUSY with -1/-1 (superlock 9 -> 4).
- **Empty log + "changed"** reseeds the record index from the region
  (`sqlite3WalBfDbChanged`).
- **Classified:** rdonly, memdb1, tkt3457, io, shortread1, exclusive2, interrupt2.
- **Open owner decision:** should the LAST close merge into base pages, so a cleanly closed
  BF database is an ordinary format-2 file (memdb1, and stock compatibility)?
- **superlock 6.x:** investigated, not fixed (files swapped under a stale -shm).
- `gate --full`: 60/60.

### 2026-10-26 (cont.) — Claude Opus 5.5 — last close merges into base pages (owner decision)

- **Owner: yes.**  The last connection to close merges every record into the base b-trees
  and frees the region (`sqlite3BfBtreeCloseCheckpoint`, main.c).  A cleanly closed BF
  database is now an ordinary format-2 SQLite file: stock reads it, and so do
  sqlite3_deserialize and rollback mode.
- **How "last" is detected:** `sqlite3PagerBfLockLast`, an EXCLUSIVE lock on the database
  file, the same test sqlite3WalClose uses; the lock is kept until close.  Other closers keep
  the PASSIVE region checkpoint.
- **Cost:** a full merge, once per database, at the last close.
- **Side effect:** that close writes when a region exists.  e_walckpt's xWrite callback then
  touches the closing handle and segfaults, so the script stops early; its lower error count
  is NOT a fix.
- **bench/region_repro.sh** now ends the BF load with kill -9 (an unclean end keeps the
  region to seed from).  It also checks that stock reads the file after a clean last close.
- Verified: gate --full 60/60; hand checks: format 0202 after close, stock reads every row.
- **Refined the same day:** merge only when the log has frames not yet backfilled
  (`nLog>nCkpt`), which is when stock's close writes the file.
  - The unconditional version made a read-only session rewrite a region file
    (waloverwrite-1.x.9, a new failure), and made e_walckpt's write callback crash the
    harness at close.
  - Both are fixed; region_repro checks that a read-only close leaves the file alone and
    that a writing close merges it.  gate --full 60/60.

### 2026-10-26 (cont.) — Claude Opus 5.5 — class A of the remaining suite failures: the WAL footprint

- **Breakdown of the remaining failures** (SQLITE_SUITE.md): 72% WAL/db size and frame counts,
  11% frame format (walcksum), 8% memory/stats accounting.  The owner chose to attack class A.
- **Empty-region fix.**  The region step no longer writes a pages-only segment when no region
  exists; a checkpoint of unbuffered rows now matches stock exactly.  wal5 188->136,
  wal 93->41, walbak 11->6.
- **SQLITE_PROTOCOL fix.**  `walIndexRecover` skips the CKPT lock that BF's checkpoint holds
  (walsetlk 1.7).
  - A first version set `ckptLock` and LOST committed rows in the crash oracles (gate red,
    51/60).  It was reverted; the narrow version is gate-green 60/60.
- **Stated limit:** FULL+ checkpoints with an older reader return BUSY (the region commit
  adds frames that reader cannot see).
- **Class U resolved.**
  - e_walauto was a real deviation: the 2026-10-18 auto-checkpoint throttle (for BEGIN
    CONCURRENT) broke SQLite's documented per-commit rule.
  - Fix: the throttle applies only with BEGIN CONCURRENT compiled in.  The thesis build
    checkpoints per commit past the threshold, and skips the region step while the backfill
    is still behind its last coverage (`sqlite3WalBfReuseCover`).  The WAL under a long
    reader is 0.86 MB (stock 1.58 MB), with no stall.
  - busy2 is classes D and A.
  - gate --full 60/60.
- **Documented deviations** (`test/bf/deviations.tcl` and a hook in `test/tester.tcl`,
  owner-approved).
  - Reviewed classes pass only with BF's exact recorded result.  Crashes, errors and
    hangs never pass this way.
  - Suite: 447 -> 42 errors (11 scripts); every remaining failure is listed with its
    reason in SQLITE_SUITE.md.

### 2026-10-26 (cont.) — Claude Opus 5.5 — walprotocol2 under ASan; suite at 36 / 10

- **walprotocol2's teardown crash is not a BF memory bug.**  An ASan testfixture
  (`build-asan/`, throwaway) showed it once tclsqlite's `Tcl_Alloc`/`Tcl_Free` went
  through malloc (Tcl's own allocator hides the free).
  - Chain: under lock-first, 2.2's `BEGIN EXCLUSIVE` succeeds and its transaction stays
    open, so 2.4 never takes the write lock and the test's lock callback stays armed.
  - `db2 close`'s last-close checkpoint then takes the lock, the callback runs
    `db2 eval` on the closing handle, and tclsqlite frees it mid-close.
  - Nothing reported in `sqlite3.c`.  Details in SQLITE_SUITE.md.
- **Suite: 36 errors in 10 scripts** (329,514 tests; was 42 / 11): dbstatus is clean after
  its re-record under testrunner.  superlock shows 5 (4.1 and file-swap 6.x), down from
  10 in the previous run with no code change, i.e. part of it is lock timing.

### 2026-10-30 — Claude Opus 5.5 — SQLite suite, round 8: 36 / 10 -> 25 / 4, no hang

- **Write buffering only in WAL mode** (`bfWriteBufferOk`, `src/bf_btree.c`).  This gates
  insert, blind insert, update and write-back delete.
  - Why: a rollback-journal commit already flushed every buffered record into base pages, so
    buffering there only moved the page writes and their journal to COMMIT.
  - That broke the mid-transaction journal tests: tkt3457, pager1-33, io-4.2.2, exclusive-6.2,
    and sharedA's hang.
  - Reads keep the record cache in every mode.  All benchmark configs are WAL; the harness
    loader (`journal_mode=off`) now writes through.
- **Benign hint allocations:** `sqlite3BfLeafBitSet` and the descent-shortcut scratch
  (`btreeBfServeFromCache`) swallow NOMEM by design.  They are now bracketed with
  BeginBenignMalloc (malloc-6, malloc-26; found with a gdb breakpoint on `sqlite3Fault`).
- **Without BEGIN CONCURRENT, stock's WRITE-lock behaviour.**  Both mechanisms below exist only
  for group commit, which `SQLITE_OMIT_CONCURRENT` never arms:
  - C4c lock-first (`btree.c`) is now compiled only with concurrency.  It caused the
    walprotocol2 teardown crash and the class D/W deviations.
  - `walWriteLock`'s 100 ms in-process wait is likewise compiled only with concurrency.  busy2
    waited 3.0 s on a 1 s busy timeout; it now waits 1.005 s.
- **Deviations:** 31 entries pruned because they now pass natively (384 left).  wal2-5.1 was
  re-recorded (the region step's CKPT then WRITE), cache-1.2/2.3.6/2.3.8 were reclassified D->F
  (residency), and classes D and W are retired.
- **Suite: 25 errors in 4 scripts** (329,523 tests, 39 s, no hang).
  - Left: walcksum (16, frame format, Tcl errors), superlock (5, file swap, excluded),
    exclusive2 2.4/2.6/2.7 (3, residency: BF reports the zeroed file as malformed instead of
    serving stale cache), concurrent9 (out of scope).
  - gate --full 60/60 after each change.

### 2026-12-15 — Claude Opus 5.5 — SQLite suite, round 9: 25 / 4 -> 1 / 1 (the shared stock baseline)

- **Bug fixed, superlock 6.7/6.8/6.14/6.15: a stale record cache after a file swap.**
  - The swap happens under a superlock, which zeroes the wal-index header.  With both logs
    empty, BF's snapshot id (mxFrame, salts) is (0,0,0) before and after.
  - The superlock connections' close ran BF's PASSIVE region checkpoint
    (`sqlite3BfBtreeCloseCheckpoint`).  Its read transaction ran recovery and rewrote the
    header.  So the surviving connection saw no "changed", never reached
    `sqlite3WalBfDbChanged`, and kept serving the old database's records, `sqlite_master`
    included.
  - Fix (`src/btree.c`): close does no checkpoint when its log is empty and no deferred
    commit is pending, as stock's non-last close.  NOT `nLog<=nCkpt`: stock's backfill
    counts record frames as backfilled though no page holds them, and that version kept
    walbak-4.x.6's log.
  - superlock-4.1 recorded, class A (one 64 B record frame = 4 frame slots).
- **True baseline measured:** stock built with the thesis flags
  (`-DSQLITE_OMIT_BF_CACHE -DSQLITE_OMIT_CONCURRENT`, `build-test-stock-noconc/`).
  - Result: 4 errors / 329,411 tests, all in concurrent9.  The script has no
    `ifcapable concurrent` guard.
  - Owner: report concurrent9 as the shared baseline, and leave the upstream test as is.
- **Error deviations (owner decision):** `::bf_deviation_error(name)` in
  `test/bf/deviations.tcl`, checked in `tester.tcl`'s error branch, holds BF's exact error
  message.
  - Recorded: walcksum's 16 (class B, the fixed-frame helper's Tcl errors) and exclusive2
    2.4/2.6/2.7 (class F, "malformed" instead of a resident stale cache).
  - Caveat: walcksum is now 70/95 deviations, so it no longer checks BF's checksums.
- **Suite: 1 error / 329,523 tests (concurrent9-1.3), against stock's 4 with the same
  flags.**  gate --full 60/60 with the btree.c change.

### 2026-12-15 (cont.) — Claude Opus 5.5 — ported to SQLite 3.55.0 (branch `upgrade-3.55`)

- **Method: a true 3-way merge.**
  - The fork's root `2c93b1dcd` is upstream `version-3.52.0` plus a `.gitignore`;
    tree-checked against the tag.
  - Commit `upstream-3.55.0` is tag `version-3.55.0` (65ceee7c9) plus that `.gitignore`, with
    the root as its parent.  Merging it makes git diff both sides against pristine 3.52.0.
  - Remote `upstream` = github.com/sqlite/sqlite (shallow fetch).
  - upstream `begin-concurrent` (already on 3.55.0, 2026-12-07) was the reference for every
    BC-vs-trunk overlap.  BC itself was NOT updated: minimal change.
- **Conflicts:** 6 files, 12 hunks.
  - backup.c: the destination btree is now looked up lazily, so BF's `sqlite3BtreeBfVacuum`
    runs on `p->pDest` after `p->pDest = pDest`.
  - btree.c:
    - overflow refcount check, then BC's `setMempageRoot` (upstream BC's order);
    - `accessPayloadChecked`'s new SQLITE_MOVED contract: BF's
      `sqlite3BtreePayloadChecked` no longer restores the cursor and reads.  A non-valid
      cursor goes to `accessPayloadChecked`; the caller retries;
    - `clearDatabasePage` (ours: BC already had the depth limit);
    - integrity_check (new assert + BF count).
  - pager.h, wal.h, wal.c, sqliteInt.h: declarations side by side.
- **API changes:**
  - `sqlite3VdbeAddOp4Dup8`/`P4_INT64` -> `sqlite3VdbeAddInt64` (39 in bf_config.c);
  - `getVarint` -> `sqlite3VarintValue`;
  - `checkOom(pCheck, rc)`.
- **Bugs that 3.55's new tests found in BF:**
  - **pcacheleak-2.0, heap addresses leaked as rowids.**  An overread past a page buffer
    reached pExtra's PgHdr pointer.  Fix: `BF_PAGE_OVERRUN`, 8 zero bytes after each page
    buffer.
  - **`hard_heap_limit` tests (fossildelta.clitest, misc005.sql).**  The 8 MiB ring came
    with EVERY page cache, `:memory:`, temp and ephemeral tables included.
    - Owner: no ring for in-memory databases.  Now the ring is allocated on attach
      (`sqlite3BfCacheEnsureRing`), and memDb/tempFile pagers never attach.
    - `:memory:` now starts at 70 KB (was 8.4 MB); file databases are unchanged.
  - **Latent double free** in `sqlite3BfCircularBufferInit`'s failure path, exposed by
    wal4/withM OOM injection.
- **Suite (3.55, veryquick, OMIT_CONCURRENT):** BF 1 error / 335,280 (concurrent9-1.3);
  stock with the same flags 4 / 335,198 (concurrent9).
  - Re-recorded: expridx2-1.3 (A, new), memsubsys1-4.4 (C).  memsubsys1-2.3 was deleted
    upstream.
  - Gotcha: build the CLI with the same OPTIONS.  testrunner's CLI ignores them, so a "stock"
    dir ran BF's CLI.
- **Benchmarks:** no number survives the port unchecked.  Cross-version comparisons are not
  valid (cross-campaign rule).  The next campaign should carry `--pre` = the 3.52 HEAD
  (`1e5943104`) to measure the port itself.

### 2026-12-22 — Claude Opus 5.6 — D3c: a cached row is updated without reading its leaf

- Starting revision/state: `c3bca750e` (`thesis`), branch `thesis-update-serve`, worktree
  `../bf-update-serve`.  Owner: "build #1 in a thesis branch" (cause 2 of the 2026-10-07 write-arm
  diagnosis: a write cursor was never served, so every UPDATE read its leaf).
- **Mechanism.**
  - `sqlite3BfBtreeDescentServe` now serves a WRITE cursor's point seek.  The cursor is left as for
    a read (`BTCF_BfLeaf`: parked on the leaf's parent, `bfLeaf` = the unread leaf).
  - `sqlite3BtreeInsert` buffers the new value against `bfLeaf` (`sqlite3BfBtreeUpdateCell`, which
    already keyed by it, as blind insert does).  `sqlite3BtreeDelete` buffers its tombstone the same
    way, so DELETE by rowid gains too.
  - Whatever cannot be buffered (overflow value, SAVEPOSITION, full mini-page) descends to the leaf
    and takes the old paths unchanged.
- **The trap: `BtCursor.bfNoServe`.**  BtreeInsert and BtreeDelete re-seek their own cursor in
  about ten places and then use `pPage`.  A serve there would write to an INTERIOR page.  Both set
  `bfNoServe` for their whole body.
- Not served: rollback-journal mode, blob handles, an active BEGIN CONCURRENT transaction.
- Switch `SQLITE_BF_NO_WRITE_SERVE` (SUT `bf_nowserve`).  Counters `write_served`,
  `write_served_updates`, `write_served_deletes`, `write_served_leaf` (had to read the leaf after
  all).  `seek_served` stays read-only, so the read hit rate keeps its meaning.
- **Older wrong-answer bug found and fixed (present in `c3bca750e`).**
  - A scan whose table is written mid-scan by the same connection saves its position and re-seeks
    it at the next step.  If that row was cached, the re-seek was served leaf-less and
    btreeNext/btreePrevious stepped from the parent page.
  - Forwards, rows were skipped; backwards, a row repeated, without end if the caller wrote again
    on seeing it.
  - Fix: `btreeRestoreCursorPosition` never serves.  `bench/restore_serve_repro.c`, gate task
    `repro:restore_serve`: BUG on the old amalgamation, OK now.
- **Oracle:** `bench/gen_write_serve_stress.py`, the 10th generator (rows read first, then written
  by every route: triggers on the same table, UPSERT, REPLACE, rowid changes, RETURNING, UPDATE
  FROM, constraint failures, 512 B pages).  Mutant with `bfNoServe` ignored: 12/36 diverge.
- **File reads per single-row UPDATE commit** (counted at xRead; one run each, NOT a campaign):
  400k rows x 100 B, 8 MiB cache, zipf 0.9, 250k warmup + 100k measured, default autocheckpoint.

  | keys | stock db / wal | bf_nowserve db / wal | bf db / wal |
  |---|---|---|---|
  | scrambled | 0.567 / 0.782 | 1.167 / 0.287 | **0.576 / 0.288** |
  | raw (clustered) | 0.290 / 0.544 | 1.086 / 0.866 | 0.944 / 0.809 |

  - Scrambled: -51% main-database reads, level with stock.  Raw: -13%, still 3.3x stock: only 24% of
    the updates found their row cached there (59% scrambled).
  - No throughput was measured.  Stock's budget here has no interior-page credit.
- Validation:
  - `gate --full --jobs 4`: 60/61, and `ring_repro` (failed only for the missing dataset in the new
    worktree) passes once v100.db is linked.
  - SQLite suite, veryquick, OMIT_CONCURRENT: 1 error / 335,271 (concurrent9-1.3, the shared
    baseline).
  - BEGIN CONCURRENT: mwriter sweep seeds 1-2 and mt sweep seed 1 (MT_SMALL=1), 0 failed.
- Exact next action: a write campaign with `bf_nowserve` as the ablation axis (stock with interior
  credit, direct I/O); then the clustered case, where the row is rarely cached.

### 2026-12-22 — Claude Opus 5.6 — M2a: a merge-on-full caches the whole leaf (`write_load_full_page`)

Branch `thesis-write-full-page`, on top of `thesis-update-serve`.

- **Why.**  D3c served only 24-29% of clustered updates.  Not eviction: at 32 MiB nothing was
  evicted.  A hot leaf has ~36 hot rows and its mini-page is capped at 2048 B (~16 of them); when it
  filled it was merged, compaction dropped the now-clean records, and it restarted almost empty.
  The reference merges at the same point and then caches the whole leaf (`mini_page_op.rs`,
  `write_load_full_page`, default true).
- **Mechanism.**
  - `BfMapEntry.pFull`: the full page is now held BESIDE the mini-page (it took the slot of the
    unused `diskOffset`; `BF_LOC_FULL` is gone).  The copy equals the base page, which buffered
    records do not change, so both can be valid at once.
  - `sqlite3BfBtreeMergeFullLeaf` marks the leaf (`bWantFull`) when the mini-page was at the cap.
    `sqlite3BfFullPageCapture` copies it when the pager releases it clean (`bfCacheUnpin`), so the
    copy costs a memcpy and no read.
  - `pager_write` marks a copy stale instead of dropping it; the next clean release refreshes it in
    place.  A drop would leave a page-sized orphan in the ring per commit.
- **Difference from the reference:** it applies later writes INTO the full page; we buffer them in a
  mini-page beside it, because the pager serves the copy as the base page.  So `write_served` does
  not rise: a miss still descends to the leaf, but gets it by memcpy.
- Switch `SQLITE_BF_NO_WRITE_FULL_PAGE` (SUT `bf_nowfull`).  Counters `full_page_wants`,
  `full_page_writes`, `full_page_refreshes`.
- **File reads per single-row UPDATE commit** (same driver and workload as D3c; one run each, NOT a
  campaign, no throughput measured):

  | keys, cache | stock db / wal | bf_nowfull db / wal | bf db / wal |
  |---|---|---|---|
  | raw (clustered), 8 MiB | 0.290 / 0.544 | 0.944 / 0.809 | 0.706 / 0.706 |
  | raw, 32 MiB | 0.057 / 0.544 | 0.596 / 0.236 | **0.192 / 0.080** |
  | scrambled, 8 MiB | 0.567 / 0.782 | 0.576 / 0.288 | 0.583 / 0.297 |
  | scrambled, 32 MiB | 0.154 / 0.782 | 0.241 / 0.058 | 0.239 / 0.058 |

  Cost at 8 MiB: 5.5% (raw) and 3.5% (scrambled) more WAL bytes; none at 32 MiB.  Stock's budget
  has no interior-page credit.
- **Bugs in the new code, found by the new oracle and fixed before commit:**
  - A clean record write was skipped as redundant whenever a copy existed, although the mini-page
    beside it still held the key's OLD record.  Now skipped only if it has none.
  - `bNoCapture`: a full rollback empties the cache, then releases cursors' pages, then restores the
    database.  A spilled leaf is "clean" in between with uncommitted content.  Found by reading, not
    by a failing test; capture is off for that window.
- **Older data-loss bug found and fixed (present in `c3bca750e`), deferred commit only.**
  - With `bf_deferred_commit`>1, a spill could write earlier transactions' deferred commits into the
    current transaction's frames.  `ROLLBACK TO` dropped those ops at once, since their content was in
    base pages it does not undo; a later full `ROLLBACK` undid those too and the acknowledged writes
    were gone.
  - Fix: `sqlite3WalSavepointUndo` leaves the prune pending and `sqlite3BfBtreeSavepointCarry` moves
    the ops to the carry.  `bench/savepoint_carry_repro.sh` (15 statements), gate task
    `repro:savepoint_carry`: BUG on the 3.55 port, OK now.
- **Oracle:** `bench/gen_write_full_stress.py`, the 11th generator.  Mutants on
  the final code: a copy never marked stale fails 72/72; a copy taken from the still-dirty page
  fails 12/72.
- Validation:
  - `gate --full --jobs 4`: 62/62 in 507 s.  New generator, 16 seeds x 4 variants x 3 journals:
    192/192; also clean on the audit build and on `SQLITE_BF_NO_WRITE_FULL_PAGE` (48/48 each).
  - SQLite suite, veryquick, OMIT_CONCURRENT: 1 error / 335,271 (concurrent9, the shared baseline).
- Exact next action: a write campaign with `bf_nowserve` and `bf_nowfull` as ablation axes.
