/*
** 2024 January 01
**
** The author disclaims copyright to this source code.  In place of
** a legal notice, here is a blessing:
**
**    May you do good and not evil.
**    May you find forgiveness for yourself and forgive others.
**    May you share freely, never taking more than you give.
**
*************************************************************************
** BF-Tree btree integration hooks.
**
** Phase 1 keying: BF read-cache records are keyed by the LEAF page the cursor
** descends to (bfCursorLeafPgno), giving one mini-page per hot leaf — buffer
** capacity proportional to the working set and range locality.  SQLite's own
** descent through the inner pages is the routing structure; the existing
** pgno-keyed mapping table works unchanged.  The per-leaf key is read by the
** moveto BF hook, payload fetch, promotion, phantom and write-through cache,
** all AFTER the descent has reached a leaf (a leaf may split — Stage 1.4 will
** re-route records; stale wrong-leaf entries are merely unreachable, never
** wrong, because reads only ever consult the leaf the key descends to).
**
** Cache model (Phase 0/1 — write-through, no durable buffering):
**   - INSERT/UPDATE → base-page write, then the record is mirrored into the
**     leaf's mini-page as BFOP_CACHE (clean).
**   - DELETE → base-page delete, then a clean BFOP_PHANTOM on the leaf
**     suppresses any stale cached row for that key.
**   - SELECT point lookup → leaf mini-page check serves CACHE / reports
**     PHANTOM-as-absent; a miss reads the base page and may promote the row.
**   - No BFOP_INSERT/BFOP_DELETE dirty records exist in this phase, so flush,
**     scan-prep and eviction never have buffered writes to apply.  Durable
**     write-buffering (per-leaf) returns in later stages.
*/
#include "sqliteInt.h"
#include "btreeInt.h"
#include "bf_cache.h"
#if defined(SQLITE_BF_INSERT_BUFFERING) && !defined(SQLITE_OMIT_BF_CACHE)
#include "bf_wal.h"   /* record-batch codec for commit-time WAL logging */
#endif

#ifdef SQLITE_BF_DEBUG
#include <fcntl.h>
#include <unistd.h>
static void bfBtreeTrace(const char *zTag, const void *pPtr, int n){
  char zBuf[256];
  int nOut = snprintf(zBuf, sizeof(zBuf), "bfbtree: %s ptr=%p size=%d\n", zTag, pPtr, n);
  int fd = open("/home/yawd/Projects/tfg-stuff/sqlite/build/bf-allocs.log",
                O_WRONLY|O_CREAT|O_APPEND, 0644);
  if( fd>=0 ){ write(fd, zBuf, nOut); close(fd); }
}
#define BF_BT_TRACE(t,p,n)  bfBtreeTrace(t,p,n)
#else
#define BF_BT_TRACE(t,p,n)  ((void)0)
#endif

#ifndef SQLITE_OMIT_BF_CACHE

/* -------------------------------------------------------------------------
** Internal helpers
** ----------------------------------------------------------------------- */

static int btreeUsesBfCache(BtShared *pBt){
  if( !pBt || !sqlite3BfCacheEnabled() ) return 0;
  /* BF is unsupported on auto-vacuum databases (Stage 1.5 page-lifecycle).
  ** Auto/incremental vacuum moves pages to new page numbers via relocatePage,
  ** which would silently invalidate (or, for a dirty mini-page, corrupt) the
  ** per-leaf cache keyed by the old pgno.  Rather than hook relocatePage to
  ** re-key every entry, we declare the combination unsupported and disable BF
  ** here: no mini-page is ever created for an auto-vacuum DB, so relocatePage
  ** never observes one.  Every relocatePage call site is already gated on
  ** pBt->autoVacuum, so this single check fully closes the hole.  The base
  ** B-tree still works normally — the database just runs without BF caching.
  ** (See BF_TREE_DESIGN.md.) */
  if( pBt->autoVacuum ) return 0;
  return 1;
}

/*
** Get the BfCache for a cursor's B-tree.  Returns NULL when:
**   - BF is globally disabled
**   - No per-pager cache has been created yet
**   - bBypassActive is set (prevents re-entrant BF writes during flush)
**
** As a side-effect, lazily records the BtShared back-pointer in the cache.
*/
static BfCache *btreeGetBfCache(BtShared *pBt){
  BfCache *pBf;
  if( !pBt || !btreeUsesBfCache(pBt) ) return 0;
  pBf = sqlite3PagerGetBfCache(pBt->pPager);
  if( !pBf ) return 0;
  if( pBf->bBypassActive ) return 0;
  if( !pBf->pBtShared ) pBf->pBtShared = pBt;
  return pBf;
}

/*
** True when a write may be buffered in the record cache instead of reaching
** its base page.  Only in WAL mode: there a commit persists records as record
** frames.  A rollback-journal commit flushes every buffered record into base
** pages anyway (sqlite3BtreeCommitPhaseOne), so buffering would only move the
** same page writes -- and the journal they create -- to COMMIT, which breaks
** what that mode promises about the journal mid-transaction (hot-journal
** recovery copies it; tkt3457, pager1-33, io-4.2, exclusive-6, sharedA).
** Reads keep the record cache in every mode.
*/
static int bfWriteBufferOk(BtShared *pBt){
  return btreeGetBfCache(pBt)!=0 && sqlite3PagerIsWal(pBt->pPager);
}

/*
** Encode a rowid as an 8-byte big-endian key (same encoding used across
** all BF record operations so lookups and writes are consistent).
*/
static void bfEncodeRowid(i64 rowid, u8 *pBuf){
  /* Sign bit flipped (2026-10-01), so that byte order -- the order of every
  ** mini-page and of the merge scans that walk one -- is numeric order.  Plain
  ** two's complement sorted -1 after +5: a buffered negative rowid came back
  ** last from ORDER BY id, was missed by WHERE id<0, and a merge scan built
  ** from it returned rows out of order.  The bytes are logged verbatim, so
  ** this changed the WAL payload to v4 (bf_wal.h). */
  u64 u = (u64)rowid ^ ((u64)1<<63);
  int i;
  for(i=7; i>=0; i--){ pBuf[i]=(u8)(u&0xff); u>>=8; }
}
void sqlite3BfEncodeRowid(i64 rowid, u8 *pBuf){ bfEncodeRowid(rowid, pBuf); }
static i64 bfDecodeRowid(const u8 *pKey){
  u64 u = 0;
  int i;
  for(i=0; i<8; i++) u = (u<<8) | pKey[i];
  return (i64)(u ^ ((u64)1<<63));
}

/*
** Page number the BF per-leaf cache keys by (Phase 1 keying): the leaf the
** cursor is currently positioned on.  A record lives in the mini-page of the
** leaf that holds — or, for a phantom, would hold — the row, so the read
** check, payload fetch, promotion, phantom and write-through caches all agree
** on one key per row.  Returns 0 when the cursor is not validly positioned on
** a non-schema leaf; the caller must then refuse the BF op and use the base
** page (a cache miss is always safe).
*/
static u32 bfCursorLeafPgno(BtCursor *pCur){
  MemPage *pPage;
  if( !pCur || pCur->eState!=CURSOR_VALID ) return 0;
  /* Descent shortcut (Stage 1.6): the row is being served straight from the
  ** BF mini-page and the leaf was never read, so pCur->pPage is the PARENT
  ** interior page.  The leaf the record belongs to is recorded in bfLeaf. */
  if( (pCur->curFlags & BTCF_BfLeaf)!=0 ){
    return pCur->bfLeaf>1 ? pCur->bfLeaf : 0;
  }
  pPage = pCur->pPage;
  if( pPage==0 || !pPage->leaf || pPage->pgno<=1 ) return 0;
  return pPage->pgno;
}

/*
** Record the owning table's root page on the mini-page mapped under leaf
** pgno `leaf`.  The cache layer (sqlite3BfRecordWrite) creates new mini-pages
** with rootPgno defaulted to the map key (the leaf), because it cannot know
** the table root; the btree layer does.  Call this right after every
** leaf-keyed write so the flush machinery can open its replay cursor on the
** real root (bfFlushOneMiniPage) and group "all dirty leaves of table X".
** No-op if the entry is absent (write was refused) or root is invalid. */
static void bfTagLeafRoot(BfCache *pBf, u32 leaf, u32 root){
  BfMapEntry *pEntry;
  if( !pBf || leaf==0 || root<=1 ) return;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( pEntry && pEntry->locType==BF_LOC_MINI && pEntry->pPage ){
    ((BfMiniPage*)pEntry->pPage)->rootPgno = root;
  }
}

/* -------------------------------------------------------------------------
** Flush callbacks — apply BFOP_INSERT / BFOP_DELETE to base B-tree pages
** ----------------------------------------------------------------------- */

/*
** Context passed to the per-record apply callback.
*/
typedef struct BfApplyRecCtx BfApplyRecCtx;
struct BfApplyRecCtx {
  BtCursor *pCur;    /* write cursor positioned on the target table */
  int nApplied;      /* records successfully written */
  int nErrors;       /* records that failed */
  int rc;            /* the first failure; it stops the replay */
#ifdef SQLITE_BF_RECOVERY_TRACE
  Pgno ownerPgno;    /* logged leaf identity being diagnosed */
#endif
};

/*
** Apply one BFOP_INSERT or BFOP_DELETE record to the base B-tree.
** Called by sqlite3BfMiniPageIterate during a table flush.
**
** The first failure stops the replay.  A btree write that fails (NOMEM in a
** balance, an I/O error journalling a page) may leave the tree inconsistent;
** SQLite's answer is to fail the statement and let the statement or
** transaction rollback restore the pages, never to keep writing.  This used
** to count the failure and carry on, and every caller up to the commit
** ignored it: under a journal-mode COMMIT the transaction committed without
** the rows the failed flush should have written (triggerA-3 malloc tests,
** 2026-10-25).  See bfFlushFail.
*/
static int bfApplyOneRecord(void *pCtx, const u8 *pKey, int nKey,
                            const u8 *pVal, int nVal, u8 opType){
  BfApplyRecCtx *ctx = (BfApplyRecCtx*)pCtx;
  BtCursor *pCur = ctx->pCur;
  int rc;

  /* Only dirty records need to reach the base page. */
  if( opType==BFOP_CACHE || opType==BFOP_PHANTOM ) return 0;

  if( nKey!=8 ) return 0;  /* not a rowid key — skip */

  if( opType==BFOP_INSERT ){
    BtreePayload payload;
    i64 rowid = 0;

#ifdef SQLITE_BF_RECOVERY_TRACE
    int probeLoc = 0;
    Pgno probeLeaf = 0;
#endif
    rowid = bfDecodeRowid(pKey);

#ifdef SQLITE_BF_RECOVERY_TRACE
    rc = sqlite3BtreeTableMoveto(pCur, rowid, 0, &probeLoc);
    if( rc==SQLITE_OK ) probeLeaf = bfCursorLeafPgno(pCur);
    fprintf(stderr, "BFAPPLY owner=%u rowid=%lld exists=%d leaf=%u depth=%d nPage=%u rc=%d\n",
            ctx->ownerPgno, rowid, probeLoc==0, probeLeaf, pCur->iPage,
            pCur->pBt->nPage, rc);
    if( rc!=SQLITE_OK ){
      ctx->nErrors++;
      ctx->rc = rc;
      return rc;
    }
#endif

    memset(&payload, 0, sizeof(payload));
    payload.nKey  = rowid;
    payload.pData = (void*)pVal;
    payload.nData = nVal;
    payload.nZero = 0;

    rc = sqlite3BtreeInsert(pCur, &payload, 0, 0);
    if( rc==SQLITE_OK ){
      ctx->nApplied++;
    }else{
      ctx->nErrors++;
      ctx->rc = rc;
      return rc;
    }
  }else if( opType==BFOP_DELETE ){
    i64 rowid = 0;
    int loc = 0;
    rowid = bfDecodeRowid(pKey);

    rc = sqlite3BtreeTableMoveto(pCur, rowid, 0, &loc);
    if( rc==SQLITE_OK && loc==0 ){
      rc = sqlite3BtreeDelete(pCur, 0);
    }
    if( rc==SQLITE_OK ){
      ctx->nApplied++;
    }else{
      ctx->nErrors++;
      ctx->rc = rc;
      return rc;
    }
  }
  return 0;
}

/*
** Flush all dirty records in a mini-page (keyed by pgnoRoot) to the
** base B-tree using a temporary write cursor.  Called by both the
** per-table pre-scan flush and the commit-time full flush.
**
** Returns SQLITE_OK on success, else the first error; a failed base write
** also makes the error sticky (bfFlushFail) and leaves the records dirty.
*/
/*
** Remember that a flush applied leaf `leaf`'s buffered records to base pages in
** this transaction, so its commit logs a BFWAL_OP_CLEAR (bf_wal.h) and replay
** never re-applies them over the pages that now hold them.  WAL mode only:
** without a record log there is nothing to supersede.  If the list cannot
** grow, bFlushedOom makes the commit fail (sqlite3BfBtreeLogAllDirty): a commit
** that logged only SOME of its CLEARs would leave replayable ops behind a flush.
*/
static void bfNoteFlushed(BfCache *pBf, Btree *pBtree, BfMiniPage *pMini,
                          u32 root){
  BfFlushRec *f;
  int i, n, bAny = 0;
  u32 leaf = pMini->ownerPgno;
  if( leaf==0 || root<=1 ) return;
  if( !sqlite3PagerIsWal(pBtree->pBt->pPager) ) return;
  if( pBf->nFlushed >= pBf->nFlushedAlloc ){
    int nNew = pBf->nFlushedAlloc ? pBf->nFlushedAlloc*2 : 16;
    BfFlushRec *aNew = (BfFlushRec*)sqlite3_realloc64(pBf->aFlushed,
                                                      (u64)nNew*sizeof(BfFlushRec));
    if( aNew==0 ){ pBf->bFlushedOom = 1; return; }
    pBf->aFlushed = aNew;
    pBf->nFlushedAlloc = nNew;
  }
  f = &pBf->aFlushed[pBf->nFlushed];
  f->leaf = leaf;
  f->root = root;
  /* C3: the key range the merge applied -- its smallest and largest DIRTY
  ** record (records are sorted by key, memcmp order = numeric order).  Every
  ** logged op on a key in that range is in this mini-page (placement is by
  ** key), so the MERGED marker covering [lo, hi] covers exactly what the merge
  ** put into base. */
  n = sqlite3BfMiniPageCount(pMini);
  for(i=0; i<n; i++){
    const u8 *pK; int nK, nV; u8 op;
    if( !sqlite3BfMiniPageAt(pMini, i, &pK, &nK, 0, &nV, &op) || nK!=8 ) continue;
    if( op!=BFOP_INSERT && op!=BFOP_DELETE ) continue;
    if( !bAny ){ memcpy(f->lo, pK, 8); bAny = 1; }
    memcpy(f->hi, pK, 8);
  }
  if( !bAny ) return;                       /* nothing applied */
  pBf->nFlushed++;
}

/*
** A flush failed part-way through writing base pages.  Make the failure
** sticky, like the pager's errCode: until a rollback restores the pages that
** were being written, no further flush runs on the tree and every BF-aware
** btree entry point, and the commit, return rc (sqlite3BfBtreeFlushRc).
** iFlushSp is the pager savepoint depth at the failure: the failed writes are
** journalled by savepoint iFlushSp-1, so a rollback to that savepoint or an
** older one undoes them (sqlite3BfBtreeFlushUndone).  With no savepoint open
** only a full rollback does.
*/
static int bfFlushFail(BfCache *pBf, Btree *pBtree, int rc){
  if( pBf->rcFlush==SQLITE_OK ){
    pBf->rcFlush = rc;
    pBf->iFlushSp = sqlite3PagerNSavepoint(pBtree->pBt->pPager);
  }
  return rc;
}
int sqlite3BfBtreeFlushRc(Btree *p){
  BfCache *pBf;
  if( p==0 || p->pBt==0 ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  return pBf ? pBf->rcFlush : SQLITE_OK;
}
void sqlite3BfBtreeFlushUndone(Btree *p, int iSavepoint){
  BfCache *pBf;
  if( p==0 || p->pBt==0 ) return;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf && pBf->rcFlush!=SQLITE_OK && iSavepoint<pBf->iFlushSp ){
    pBf->rcFlush = SQLITE_OK;
    pBf->iFlushSp = 0;
  }
}

static int bfFlushOneMiniPage(BfCache *pBf, Btree *pBtree, Pgno pgnoRoot,
                               BfMiniPage *pMini){
  BtCursor tmpCur;
  BfApplyRecCtx ctx;
  int rc;

  if( !pBf || !pBtree || pgnoRoot==0 || !pMini ) return SQLITE_OK;
  if( pBf->rcFlush!=SQLITE_OK ) return pBf->rcFlush;
#ifdef SQLITE_BF_RECOVERY_TRACE
  fprintf(stderr, "BFFLUSH owner=%u root=%u records=%d stale=%d nPage=%u\n",
          pMini->ownerPgno, pgnoRoot, sqlite3BfMiniPageCount(pMini),
          (pMini->flags & BF_MINI_F_STALE)!=0, pBtree->pBt->nPage);
#endif
  if( !sqlite3BfMiniPageIsDirty(pMini) ) return SQLITE_OK;
  /* A flush WRITES base pages, so it needs a write transaction.  Under a read
  ** transaction the bypass cursor's inserts all fail, yet the records would be
  ** marked clean below — with Phase-2 record logging (records live in the cache
  ** + their WAL record frames until a checkpoint materialises them) that would
  ** silently destroy committed rows: the next checkpoint sees nothing dirty,
  ** materialises nothing, and resets the WAL.  Read paths must merge instead of
  ** flushing (sqlite3BtreeFirst / bfMergeSeek); refuse here so a path that has
  ** no merge support degrades to "does not see buffered rows" rather than
  ** "loses them". */
  if( pBtree->inTrans!=TRANS_WRITE ) return SQLITE_OK;

#if defined(SQLITE_BF_INSERT_BUFFERING)
  /* Group commit ordering invariant: get any pending record batch into THIS
  ** transaction's frame stream before writing base pages, so replay sees the
  ** older record frame first and the newer page image last. */
  sqlite3BfBtreeGroupStagePending(pBtree);
#endif

  memset(&ctx, 0, sizeof(ctx));
  memset(&tmpCur, 0, (size_t)sqlite3BtreeCursorSize());

  /* Take the write lock the VDBE would have taken with OP_TableLock before
  ** opening a cursor on this table.  BF opens this one itself -- outside any
  ** statement -- so nothing else does it, and btreeCursor() asserts the lock is
  ** held: every SQLITE_DEBUG build aborts on the first flush
  ** ("hasSharedCacheTableLock(...) failed").  That matters beyond tidiness,
  ** because a debug build is the fastest diagnostic this project has -- it is
  ** what found the wal-index corruption bug, firing an assert immediately where
  ** the release build only produced a confusing SQLITE_CORRUPT several
  ** statements later.  sqlite3BtreeLockTable() is a no-op on a non-shareable
  ** btree, so this costs nothing in the common build. */
  rc = sqlite3BtreeLockTable(pBtree, (int)pgnoRoot, 1);
  if( rc!=SQLITE_OK ) return rc;

  pBf->bBypassActive = 1;
  pBf->pgnoRootForFlush = pgnoRoot;
  pBf->pgnoFlushOwner = pMini->ownerPgno;

  rc = sqlite3BtreeCursor(pBtree, pgnoRoot, BTREE_WRCSR, NULL/*rowid table*/,
                          &tmpCur);
  if( rc==SQLITE_OK ){
    ctx.pCur = &tmpCur;
#ifdef SQLITE_BF_RECOVERY_TRACE
    ctx.ownerPgno = pMini->ownerPgno;
#endif
    sqlite3BfMiniPageIterate(pMini, bfApplyOneRecord, &ctx);
    sqlite3BtreeCloseCursor(&tmpCur);
  }

  pBf->bBypassActive = 0;
  pBf->pgnoRootForFlush = 0;
  pBf->pgnoFlushOwner = 0;

  /* Sticky even when the cursor never opened and nothing was written: some
  ** callers (bfFlushTableDirty) cannot report an error, and would go on to
  ** mutate the base with this leaf still dirty. */
  if( rc==SQLITE_OK ) rc = ctx.rc;
  if( rc!=SQLITE_OK ) return bfFlushFail(pBf, pBtree, rc);

  /* Every record reached the base: mark them clean. */
  if( ctx.nErrors==0 ){
    bfNoteFlushed(pBf, pBtree, pMini, (u32)pgnoRoot);
    sqlite3BfMiniPageMarkClean(pMini);
    pBf->nMergeToBase += (u64)ctx.nApplied;
    if( pMini->flags & BF_MINI_F_STALE ){
      /* A balance moved this leaf's key range while we were replaying it, so
      ** every record left here describes keys the leaf may no longer own.  They
      ** are all CLEAN now, and dropping them mid-iteration would have lost
      ** writes -- do it now that the iteration is over. */
      pMini->flags &= ~BF_MINI_F_STALE;
      sqlite3BfMiniPageDropClean(pMini);
    }
  }

  return SQLITE_OK;
}

/*
** Callback for sqlite3BfMapIterate used by sqlite3BfBtreeFlushAllDirty.
*/
typedef struct BfFlushAllCtx BfFlushAllCtx;
struct BfFlushAllCtx {
  BfCache *pBf;
  Btree   *pBtree;
  int      rc;       /* first error; stops the walk */
};


static int bfFlushAllCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfFlushAllCtx *ctx = (BfFlushAllCtx*)pCtx;
  BfMiniPage *pMini;

  if( pgno<=1 ) return 0;  /* never touch sqlite_schema or special tables */
  if( pEntry->locType!=BF_LOC_MINI ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( !pMini || !sqlite3BfMiniPageIsDirty(pMini) ) return 0;

  /* Mini-pages are keyed by LEAF pgno (Phase 1); the replay cursor must be
  ** opened on the owning TABLE root, recorded in the slab by bfTagLeafRoot. */
  if( pMini->rootPgno<=1 ) return 0;
  ctx->rc = bfFlushOneMiniPage(ctx->pBf, ctx->pBtree, (Pgno)pMini->rootPgno,
                               pMini);
  return ctx->rc!=SQLITE_OK;
}

/*
** SQLITE_DBCONFIG_RESET_DATABASE: the VACUUM that follows discards every page,
** so every buffered record is discarded too -- never merged: the database is
** being treated as empty, and merging into a table's old root ran off the end
** of it (SQLITE_CORRUPT, resetdb-620).  Each discarded leaf is noted as
** flushed, so the reset's commit logs a marker that keeps replay from bringing
** its records back.
*/
static int bfDiscardCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfFlushAllCtx *ctx = (BfFlushAllCtx*)pCtx;
  BfMiniPage *pMini;
  if( pgno<=1 || pEntry->locType!=BF_LOC_MINI ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( !pMini || !sqlite3BfMiniPageIsDirty(pMini) ) return 0;
  if( pMini->rootPgno>1 ){
    bfNoteFlushed(ctx->pBf, ctx->pBtree, pMini, pMini->rootPgno);
  }
  sqlite3BfMiniPageMarkClean(pMini);
  return 0;
}
int sqlite3BfBtreeDiscardAllDirty(Btree *p){
  BfCache *pBf;
  BfFlushAllCtx ctx;
  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf || p->inTrans!=TRANS_WRITE ) return SQLITE_OK;
  memset(&ctx, 0, sizeof(ctx));
  ctx.pBf = pBf;
  ctx.pBtree = p;
  if( sqlite3BfDirtyListIterate(pBf, bfDiscardCallback, &ctx) ){
    sqlite3BfMapIterate(pBf, bfDiscardCallback, &ctx);
  }
  pBf->bDirtyInserts = 0;
  return pBf->bFlushedOom ? SQLITE_NOMEM_BKPT : SQLITE_OK;
}

/*
** Flush ALL dirty mini-pages in pBf to their base B-tree tables.
** Called at commit time before sqlite3PagerCommitPhaseOne.  Returns the first
** error; every caller must propagate it (see bfApplyOneRecord).
*/
int sqlite3BfBtreeFlushAllDirty(Btree *p){
  BfCache *pBf;
  BfFlushAllCtx ctx;

  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return SQLITE_OK;

  ctx.pBf    = pBf;
  ctx.pBtree = p;
  ctx.rc     = SQLITE_OK;

  /* Without a write transaction nothing can be materialised (see
  ** bfFlushOneMiniPage); leave the records dirty rather than declaring them
  ** flushed. */
  if( p->inTrans!=TRANS_WRITE ) return SQLITE_OK;

  if( pBf->rcFlush!=SQLITE_OK ) return pBf->rcFlush;

  pBf->bSweepAll = 1;
  if( sqlite3BfDirtyListIterate(pBf, bfFlushAllCallback, &ctx) ){
    sqlite3BfMapIterate(pBf, bfFlushAllCallback, &ctx);   /* list overflowed */
  }
  pBf->bSweepAll = 0;
  if( ctx.rc!=SQLITE_OK ) return ctx.rc;   /* records stay dirty */
  pBf->bDirtyInserts = 0;  /* all buffered inserts materialised */
  return SQLITE_OK;
}

#if defined(SQLITE_BF_INSERT_BUFFERING)
/* -------------------------------------------------------------------------
** Phase 2 (WAL): commit-time record LOGGING (as opposed to flushing to base).
**
** Instead of merging dirty mini-page records into their base B-tree pages at
** commit (sqlite3BfBtreeFlushAllDirty, which forces 4 KB page-image WAL frames),
** we serialise each dirty-but-unlogged record into a physiological record-batch
** payload and stage it for the pending WAL commit (sqlite3PagerBfStage).  The
** records stay authoritative in the mini-page cache (still DIRTY) and are
** materialised to base lazily at checkpoint/eviction — that is the write win:
** a commit persists small records, not whole pages.
**
** Each logged record is marked (BF_KV logged flag) so a subsequent commit in the
** same WAL generation does not re-log it.  Marking happens as the record is
** appended; if any later step fails, the whole commit fails and btree rollback
** calls sqlite3BfBtreeClearCache, discarding the marks — so a mark can never
** outlive an uncommitted transaction.
** ----------------------------------------------------------------------- */
/*
** Group commit (Phase 2).  The open record batch lives on the BfCache, not on
** the stack of one commit, so consecutive transactions can pack their records
** into the SAME record frame.  With PRAGMA bf_group_commit=N a commit appends
** its records and returns without writing anything (the pager's
** "no page dirtied" early-out then makes the commit a genuine zero-byte
** operation); the N-th transaction stages the batch and its commit writes one
** record frame plus the single page-1 commit frame for the whole group.
**
** Durability trade -- BOUNDED DEFERRED DURABILITY, not group commit (plan D2):
** COMMIT returns before the records reach the OS, so a crash, even of the
** process, loses up to N-1 acknowledged commits.  This is NOT the paper's
** setting: the reference's committer waits until its record is written (no
** fsync), which is N<=1 here.  Nothing is ever LOST to a clean shutdown:
** the records stay DIRTY in the mini-page, so if the batch is never written the
** close/checkpoint flush still materialises them into base pages.
**
** Ordering invariant: the open batch MUST be staged before any base-page
** materialisation of the same records (bfFlushOneMiniPage), because staged
** record frames are emitted AHEAD of the page images in the same WAL commit —
** replay then applies the older record first and the newer page image last.
** Staging late (after a materialisation) would replay a stale record OVER the
** newer base page.
*/
typedef struct BfGroup BfGroup;
struct BfGroup {
  u8         *aBuf;     /* batch scratch buffer, szPage bytes (owned) */
  int         szPage;   /* record-frame payload size */
  BfWalBatch  batch;    /* current open (unstaged) batch */
  int         nOpen;    /* records appended to the current batch */
  int         nTxn;     /* transactions merged into the current batch */
  u64         nStaged;  /* stats: batches handed to the WAL */
  u64         nDeferred;/* stats: commits that wrote nothing (grouped) */
  /* Carry: finished batches of COMMITTED records that exist nowhere else --
  ** a rollback took them out of the WAL stage or the open batch while
  ** rebuilding the cache (sqlite3BfBtreeRollbackRehydrate).  They are replayed
  ** by every later rollback and staged ahead of the open batch at the next
  ** staging point.  A first version replayed and dropped them, so a SECOND
  ** rollback before any commit lost the rows: found by bench/difftest.py,
  ** group 8, gen_rollback_stress. */
  u8        **apCarry;
  int         nCarry;
  int         nCarryAlloc;
};

static void bfGroupCarryFree(BfGroup *g){
  int i;
  for(i=0; i<g->nCarry; i++) sqlite3_free(g->apCarry[i]);
  g->nCarry = 0;
}

/* Take ownership of payload a (szPage bytes) onto the end of the carry. */
static int bfGroupCarryAdd(BfGroup *g, u8 *a){
  if( g->nCarry>=g->nCarryAlloc ){
    int nNew = g->nCarryAlloc ? g->nCarryAlloc*2 : 4;
    u8 **ap = (u8**)sqlite3_realloc64(g->apCarry, (u64)nNew*sizeof(u8*));
    if( ap==0 ){ sqlite3_free(a); return SQLITE_NOMEM_BKPT; }
    g->apCarry = ap;
    g->nCarryAlloc = nNew;
  }
  g->apCarry[g->nCarry++] = a;
  return SQLITE_OK;
}

typedef struct BfLogAllCtx BfLogAllCtx;
struct BfLogAllCtx {
  Pager      *pPager;   /* stage target (WAL) */
  BfGroup    *pGroup;   /* the cache's open batch */
  int         rc;       /* first error encountered, sticky */
};

/* The cache's open batch, allocated on first use.  NULL only on OOM. */
static BfGroup *bfGroupGet(BfCache *pBf, int szPage){
  BfGroup *g = (BfGroup*)pBf->pGroupCommit;
  if( g==0 ){
    if( szPage<=0 ) return 0;
    g = (BfGroup*)sqlite3_malloc(sizeof(*g));
    if( g==0 ) return 0;
    memset(g, 0, sizeof(*g));
    g->aBuf = (u8*)sqlite3_malloc(szPage);
    if( g->aBuf==0 ){ sqlite3_free(g); return 0; }
    g->szPage = szPage;
    sqlite3BfWalBatchInit(&g->batch, g->aBuf, g->szPage);
    pBf->pGroupCommit = (void*)g;
  }
  return g;
}

/* Finish and stage the open batch (if non-empty), then re-open it empty. */
static void bfGroupStage(BfGroup *g, Pager *pPager, int *pRc){
  /* Carried batches are older than the open one: they go first. */
  if( *pRc==SQLITE_OK && g->nCarry>0 ){
    int i;
    for(i=0; i<g->nCarry && *pRc==SQLITE_OK; i++){
      *pRc = sqlite3PagerBfStage(pPager, g->apCarry[i], g->szPage);
    }
    if( *pRc==SQLITE_OK ){
      g->nStaged += (u64)g->nCarry;
      bfGroupCarryFree(g);     /* the stage holds its own copies */
    }
  }
  if( *pRc!=SQLITE_OK || g->nOpen==0 ){
    if( *pRc==SQLITE_OK ) g->nTxn = 0;
    return;
  }
  sqlite3BfWalBatchFinish(&g->batch);
  *pRc = sqlite3PagerBfStage(pPager, g->aBuf, g->szPage);
  g->nOpen = 0;
  g->nTxn = 0;
  g->nStaged++;
  sqlite3BfWalBatchInit(&g->batch, g->aBuf, g->szPage);
}

/* Append one record; on a full batch, stage it and retry into a fresh one. */
static void bfLogAppendRec(BfLogAllCtx *ctx, const BfWalRec *pRec){
  BfGroup *g = ctx->pGroup;
  int wrc;
  if( ctx->rc!=SQLITE_OK ) return;
  wrc = sqlite3BfWalBatchAppend(&g->batch, pRec);
  if( wrc==BFWAL_FULL ){
    bfGroupStage(g, ctx->pPager, &ctx->rc);          /* stage what we have */
    if( ctx->rc!=SQLITE_OK ) return;
    wrc = sqlite3BfWalBatchAppend(&g->batch, pRec);  /* retry into fresh batch */
  }
  if( wrc==BFWAL_OK ){
    g->nOpen++;
  }else{
    /* A single record that will not fit an empty page-sized batch, or NOMEM. */
    ctx->rc = (wrc==BFWAL_NOMEM) ? SQLITE_NOMEM_BKPT : SQLITE_CORRUPT_BKPT;
  }
}

/*
** Stage the cache's open record batch, if any, so its frames are written by the
** WAL commit of the transaction that is running RIGHT NOW.  Called before any
** base-page materialisation (see the ordering invariant above) and whenever a
** caller needs the group forced out.  No-op when nothing is pending.
*/
void sqlite3BfBtreeGroupStagePending(Btree *p){
  BfCache *pBf;
  BfGroup *g;
  int rc = SQLITE_OK;
  if( !p || !p->pBt ) return;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return;
  g = (BfGroup*)pBf->pGroupCommit;
  if( g==0 || (g->nOpen==0 && g->nCarry==0) ) return;
  bfGroupStage(g, p->pBt->pPager, &rc);
  /* A staging failure here cannot fail the caller (flush paths return void),
  ** but it is not a correctness problem: the records are still DIRTY, so the
  ** materialisation about to run writes them to base pages instead. */
}

/*
** Release the open batch (cache teardown).  Any records still in it are dirty
** in the mini-pages, so the close-time flush has already materialised them.
*/
void sqlite3BfBtreeGroupFree(BfCache *pBf){
  BfGroup *g;
  if( !pBf || !pBf->pGroupCommit ) return;
  g = (BfGroup*)pBf->pGroupCommit;
  bfGroupCarryFree(g);
  sqlite3_free(g->apCarry);
  sqlite3_free(g->aBuf);
  sqlite3_free(g);
  pBf->pGroupCommit = 0;
}

/*
** Group-commit statistics for PRAGMA bf_cache_stats.
*/
void sqlite3BfBtreeGroupStats(Btree *p, u64 *pStaged, u64 *pDeferred,
                              int *pPending){
  BfCache *pBf = 0;
  BfGroup *g = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pBf ) g = (BfGroup*)pBf->pGroupCommit;
  if( pStaged )   *pStaged   = g ? g->nStaged   : 0;
  if( pDeferred ) *pDeferred = g ? g->nDeferred : 0;
  if( pPending )  *pPending  = g ? g->nTxn      : 0;
}

static int bfLogAllCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfLogAllCtx *ctx = (BfLogAllCtx*)pCtx;
  BfMiniPage *pMini;
  int i, n;

  UNUSED_PARAMETER(pgno);
  if( ctx->rc!=SQLITE_OK ) return 0;
  if( pgno<=1 || pEntry->locType!=BF_LOC_MINI ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( !pMini ) return 0;

  n = sqlite3BfMiniPageCount(pMini);
  for(i=0; i<n; i++){
    const u8 *pKey, *pVal;
    int nKey, nVal;
    u8 op;
    BfWalRec rec;
    if( !sqlite3BfMiniPageDirtyUnloggedAt(pMini, i, &pKey,&nKey,&pVal,&nVal,&op) ){
      continue;
    }
    rec.pgno = pMini->ownerPgno;                     /* cache/replay leaf key */
    rec.rootPgno = pMini->rootPgno;                  /* owning table root */
    rec.op   = (op==BFOP_DELETE) ? BFWAL_OP_DELETE : BFWAL_OP_INSERT;
    rec.nKey = (u32)nKey;
    rec.pKey = pKey;
    rec.nVal = (op==BFOP_DELETE) ? 0 : (u32)nVal;
    rec.pVal = (op==BFOP_DELETE) ? 0 : pVal;
    bfLogAppendRec(ctx, &rec);
    if( ctx->rc!=SQLITE_OK ) return 0;               /* stop: flag stays set */
    sqlite3BfMiniPageMarkLoggedAt(pMini, i);         /* safe: see header note */
  }
  /* The loop ran to the end, so every dirty record on this page is now in a
  ** record batch.  Only here is it safe to clear the hint -- an early return
  ** above leaves it set, which keeps the page on the unlogged list and gets it
  ** retried on the next commit rather than silently dropped. */
  pMini->flags &= ~BF_MINI_F_UNLOGGED;
  return 0;
}

/*
** Append a BFWAL_OP_MERGED for every leaf this transaction merged, and empty
** the list.  Returns how many were appended (0 on error: ctx->rc is set).
**
** They go into the batch AHEAD of the commit's own dirty records: a record
** buffered after the merge, in the same transaction, is newer than the page
** image and must survive replay (it follows the marker in the log), while
** every op already in the log is older.  snap is the transaction's snapshot
** frame, start the first frame of this commit (C3, bf_wal.h): ops other
** transactions committed in between were not in our page images.
*/
static int bfLogClears(BfCache *pBf, BfLogAllCtx *ctx){
  int i, n = 0;
  u32 snap, start;
  /* Our frames follow the HEAD of the log.  Inside a BEGIN CONCURRENT commit
  ** this connection's own WAL header is still its snapshot at this point
  ** (btreeFixUnlocked upgrades it later in CommitPhaseOne): taking start from
  ** it made the marker cover rows other transactions committed in between
  ** (mwriter_oracle seed 2, 2026-10-18). */
  start = sqlite3PagerBfHeadFrame(ctx->pPager) + 1;
  snap = pBf->bConcSnap ? pBf->iConcSnap : start - 1;
  for(i=0; i<pBf->nFlushed && ctx->rc==SQLITE_OK; i++){
    BfWalRec rec;
    u8 aKey[16], aVal[8];
    memcpy(aKey, pBf->aFlushed[i].lo, 8);
    memcpy(aKey+8, pBf->aFlushed[i].hi, 8);
    aVal[0] = (u8)(snap>>24); aVal[1] = (u8)(snap>>16);
    aVal[2] = (u8)(snap>>8);  aVal[3] = (u8)snap;
    aVal[4] = (u8)(start>>24); aVal[5] = (u8)(start>>16);
    aVal[6] = (u8)(start>>8);  aVal[7] = (u8)start;
    memset(&rec, 0, sizeof(rec));
    rec.pgno = pBf->aFlushed[i].leaf;
    rec.rootPgno = pBf->aFlushed[i].root;
    rec.op = BFWAL_OP_MERGED;
    rec.pKey = aKey; rec.nKey = 16;
    rec.pVal = aVal; rec.nVal = 8;
    bfLogAppendRec(ctx, &rec);
    n++;
  }
  pBf->nFlushed = 0;
  if( ctx->rc!=SQLITE_OK ) return 0;
  pBf->nClearLogged += (u64)n;
  return n;
}

/*
** The checkpoint's materialisation commit (bfForceBaseFlush) takes the flush
** branch, not sqlite3BfBtreeLogAllDirty, yet its flush supersedes every logged
** op just the same -- and if the checkpoint then cannot reset the log (a
** reader pins it, or the process dies before backfill) those ops are still
** replayable.  So it logs its CLEARs too, staged immediately.
*/
int sqlite3BfBtreeLogFlushMarks(Btree *p){
  BfCache *pBf;
  BfLogAllCtx ctx;
  BfGroup *g;
  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf || pBf->nFlushed==0 ) return SQLITE_OK;
  if( pBf->bFlushedOom ) return SQLITE_NOMEM_BKPT;
  g = bfGroupGet(pBf, pBf->szPage);
  if( !g ) return SQLITE_NOMEM_BKPT;
  memset(&ctx, 0, sizeof(ctx));
  ctx.pPager = p->pBt->pPager;
  ctx.pGroup = g;
  ctx.rc     = SQLITE_OK;
  bfLogClears(pBf, &ctx);
  bfGroupStage(g, ctx.pPager, &ctx.rc);
  return ctx.rc;
}

/*
** C4b: log a CKPT op (BFWAL_OP_CKPT) for the checkpoint's region commit,
** staged now so that it is this commit's last record before any further
** record the commit logs (those are newer than the region, and stay ops).
*/
int sqlite3BfBtreeLogCkpt(Btree *p, u32 iSegMx){
  BfCache *pBf;
  BfLogAllCtx ctx;
  BfGroup *g;
  BfWalRec rec;
  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return SQLITE_OK;
  g = bfGroupGet(pBf, pBf->szPage);
  if( !g ) return SQLITE_NOMEM_BKPT;
  memset(&ctx, 0, sizeof(ctx));
  ctx.pPager = p->pBt->pPager;
  ctx.pGroup = g;
  ctx.rc     = SQLITE_OK;
  memset(&rec, 0, sizeof(rec));
  {
    u8 aVal[4];
    aVal[0] = (u8)(iSegMx>>24); aVal[1] = (u8)(iSegMx>>16);
    aVal[2] = (u8)(iSegMx>>8);  aVal[3] = (u8)iSegMx;
    rec.pgno = 1;
    rec.rootPgno = 2;
    rec.op = BFWAL_OP_CKPT;
    rec.pVal = aVal;
    rec.nVal = 4;
    bfLogAppendRec(&ctx, &rec);
  }
  bfGroupStage(g, ctx.pPager, &ctx.rc);
  return ctx.rc;
}
/* C4b: committed records that only memory holds (deferred commit's open
** batch, or a carry): a checkpoint must log them before it writes the
** region, which is built from the log. */
int sqlite3BfBtreeGroupPending(Btree *p){
  BfCache *pBf;
  BfGroup *g;
  if( !p || !p->pBt ) return 0;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  g = pBf ? (BfGroup*)pBf->pGroupCommit : 0;
  return g!=0 && (g->nCarry>0 || g->nOpen>0);
}

/*
** Gather every dirty-but-unlogged BF record across all mini-pages into WAL
** record-batch payloads and stage them for the pending commit.  Does NOT touch
** the base B-tree.  Returns SQLITE_OK, or an error (NOMEM/CORRUPT) in which case
** the caller MUST fail the commit so the rollback discards the logged marks.
**
** No-op (returns SQLITE_OK) when nothing is buffered.  Must only be called in
** WAL mode — in a non-WAL journal there is no record log to ride, so the caller
** uses sqlite3BfBtreeFlushAllDirty instead.
*/
int sqlite3BfBtreeLogAllDirty(Btree *p){
  BfCache *pBf;
  BfLogAllCtx ctx;
  BfGroup *g;
  int nGroup;
  int nClear;

  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return SQLITE_OK;
  /* Nothing buffered and nothing flushed: nothing to log. */
  if( !pBf->bDirtyInserts && pBf->nFlushed==0 ) return SQLITE_OK;
  if( pBf->bFlushedOom ) return SQLITE_NOMEM_BKPT;   /* see bfNoteFlushed */

  g = bfGroupGet(pBf, pBf->szPage);
  if( !g ) return SQLITE_NOMEM_BKPT;

  memset(&ctx, 0, sizeof(ctx));
  ctx.pPager = p->pBt->pPager;
  ctx.pGroup = g;
  ctx.rc     = SQLITE_OK;

  nClear = bfLogClears(pBf, &ctx);
  if( ctx.rc!=SQLITE_OK ) return ctx.rc;

  /* Three tiers, narrowest first.  The unlogged list holds what THIS
  ** transaction dirtied; the dirty list holds every mini-page not yet in its
  ** base page (which a one-row commit has no business walking -- it was 24.9%
  ** of cycles and quadratic over a run); the map walk is the last resort.
  ** Each tier falls through only when its list could not be allocated. */
  if( sqlite3BfUnlogListIterate(pBf, bfLogAllCallback, &ctx) ){
    if( sqlite3BfDirtyListIterate(pBf, bfLogAllCallback, &ctx) ){
      sqlite3BfMapIterate(pBf, bfLogAllCallback, &ctx);   /* both overflowed */
    }
  }
  if( ctx.rc!=SQLITE_OK ) return ctx.rc;

  /* Group commit: hold the batch open across up to nGroup transactions.  A
  ** deferred commit stages nothing, so sqlite3PagerCommitPhaseOne sees no
  ** staged payload and no dirty page and writes zero bytes for it.
  **
  ** Only a RECORD-ONLY commit may be deferred.  One that also dirtied pages
  ** (a secondary index -- write-through by design -- an overflow payload, any
  ** page-path write) writes those pages NOW; deferring its records would split
  ** the transaction across two durability points, and a crash in between kept
  ** the page half.  The crash oracle measured exactly that at group 8: 22 of 40
  ** runs recovered a state no commit prefix produces, most with
  ** "wrong # of entries in index".  So such a commit takes the whole open batch
  ** with it, which also keeps every earlier deferred commit ahead of it.  A
  ** commit carrying CLEARs flushed pages by definition, possibly already
  ** spilled, so it is never deferred either. */
  nGroup = sqlite3BfGroupCommitTxns();
  g->nTxn++;
  /* Never for a BEGIN CONCURRENT transaction (2026-10-17): a deferred commit
  ** is acknowledged but in no log, so every other connection -- and every
  ** concurrent transaction's validation -- reads the state before it.  With
  ** bf_group_commit=8, bench/mt_oracle.c lost transfers at once (snapshot
  ** totals off) and mwriter_oracle failed within 30 ops.  Deferral stays what
  ** plan D2 says it is: single-writer, bounded deferred durability. */
  if( nGroup<=1 || g->nTxn>=nGroup || nClear>0
#ifdef SQLITE_BF_CONCURRENT
   || pBf->bRsActive
#endif
   || sqlite3PagerBfHasDirty(ctx.pPager) ){
    bfGroupStage(g, ctx.pPager, &ctx.rc);
  }else{
    g->nDeferred++;
  }

  /* bDirtyInserts stays set: the records are logged but still not in base, so
  ** pre-mutation flush + checkpoint/eviction flush must still run for them. */
  return ctx.rc;
}
#endif /* SQLITE_BF_INSERT_BUFFERING */

/*
** Context + callback to flush only the dirty leaves of one table (root).
*/
typedef struct BfFlushTableCtx BfFlushTableCtx;
struct BfFlushTableCtx {
  BfCache *pBf;
  Btree   *pBtree;
  Pgno     root;     /* table root whose leaves to flush */
  int      nFlushed;
};

static int bfFlushTableCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfFlushTableCtx *ctx = (BfFlushTableCtx*)pCtx;
  BfMiniPage *pMini;

  if( pgno<=1 || pEntry->locType!=BF_LOC_MINI ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( !pMini ) return 0;
  /* Cheap root test BEFORE the dirty scan: other tables' mini-pages are the
  ** common case in this iteration and rejecting them costs one compare. */
  if( pMini->rootPgno<=1 || (Pgno)pMini->rootPgno!=ctx->root ) return 0;
  if( !sqlite3BfMiniPageIsDirty(pMini) ) return 0;

  if( bfFlushOneMiniPage(ctx->pBf, ctx->pBtree, (Pgno)pMini->rootPgno, pMini) ){
    return 1;          /* sticky now: the caller reports it (FlushRc) */
  }
  ctx->nFlushed++;
  return 0;
}

/*
** Flush every dirty mini-page belonging to the table rooted at pgnoRoot to the
** base B-tree, via bypass replay cursors.  Used as the per-leaf "fallback"
** survival mechanism: it is called before any base-tree mutation that could
** rebalance or free this table's leaves (so balance/freePage2 never observe a
** dirty mini-page outside a flush), and as the pre-scan flush so a scan sees
** all buffered rows.  Returns the number of mini-pages materialised.
*/
static int bfFlushTableDirty(BfCache *pBf, Btree *pBtree, Pgno pgnoRoot){
  BfFlushTableCtx ctx;
  if( !pBf || !pBtree || pgnoRoot<=1 ) return 0;
  if( pBf->bBypassActive || pBf->bMergingActive ) return 0;
  if( pBf->rcFlush!=SQLITE_OK ) return 0;   /* see bfFlushFail */
  /* Nothing buffered anywhere ⇒ nothing to materialise.  Skips a full map walk
  ** on every mutation of a table that has no dirty records. */
  if( !pBf->bDirtyInserts ) return 0;
  /* No write transaction ⇒ nothing can be materialised (see bfFlushOneMiniPage).
  ** Must report 0: callers treat a non-zero return as "the tree changed, redo
  ** the descent", which would spin forever against an unchanged tree. */
  if( pBtree->inTrans!=TRANS_WRITE ) return 0;
  /* Nothing buffered since the last commit/rollback ⇒ no dirty mini-page can
  ** exist; skip the O(map) walk.  Conservative: never 0 while dirty. */
  if( !pBf->bDirtyInserts ) return 0;
  ctx.pBf = pBf;
  ctx.pBtree = pBtree;
  ctx.root = pgnoRoot;
  ctx.nFlushed = 0;
  pBf->bMergingActive = 1;
  if( sqlite3BfDirtyListIterate(pBf, bfFlushTableCallback, &ctx) ){
    sqlite3BfMapIterate(pBf, bfFlushTableCallback, &ctx); /* list overflowed */
  }
  pBf->bMergingActive = 0;
  return ctx.nFlushed;
}

/*
** Pre-mutation flush hook (Phase 1 per-leaf survival, conservative form).
** Called from sqlite3BtreeInsert / sqlite3BtreeDelete just before a base-tree
** modification that may rebalance or free this table's leaves.  It writes out
** every buffered (dirty) record of the cursor's table so that the subsequent
** balance_nonroot / freePage2 only ever see CLEAN mini-pages (which they may
** safely drop).  Returns non-zero if anything was flushed, so the caller can
** re-seek its cursor (the flush replay invalidates open cursors).
**
** btreeGetBfCache() returns NULL while a flush is already in progress
** (bBypassActive), so this is automatically a no-op during replay — replayed
** inserts/deletes hit the base tree directly and never recurse here.
*/
int sqlite3BfBtreeFlushTableForMutation(BtCursor *pCur){
  BfCache *pBf;
  if( !pCur || !pCur->pBt || !pCur->curIntKey ) return 0;
  if( pCur->pgnoRoot<=1 ) return 0;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return 0;
  return bfFlushTableDirty(pBf, pCur->pBtree, pCur->pgnoRoot);
}

/*
** Incremental-blob write support (sqlite3BtreePutData).  Merge the cursor's
** table so the row it is on has a base cell to patch; the merge saves the
** cursor, which the caller restores.  Returns the merge's error, if any.
*/
int sqlite3BfBtreeBlobWriteBegin(BtCursor *pCur){
  BfCache *pBf;
  if( !pCur || !pCur->pBt || !pCur->curIntKey || pCur->pgnoRoot<=1 ){
    return SQLITE_OK;
  }
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return SQLITE_OK;
  (void)bfFlushTableDirty(pBf, pCur->pBtree, pCur->pgnoRoot);
  return pBf->rcFlush;
}

/*
** The base cell under pCur is about to be changed in place, bypassing
** sqlite3BtreeInsert and with it sqlite3BfBtreeCacheRecord: drop the record
** cache's clean copy of the row, or later reads serve the old bytes.  There is
** no single-record removal; dropping the leaf's clean records is correct (a
** dirty record cannot be here, the caller merged the table first).  A
** full-page copy is dropped by pager_write itself.
*/
void sqlite3BfBtreeForgetRow(BtCursor *pCur){
  BfCache *pBf;
  BfMapEntry *pEntry;
  u32 leaf;
  if( !pCur || !pCur->pBt || !pCur->curIntKey ) return;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return;
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( pEntry && pEntry->locType==BF_LOC_MINI && pEntry->pPage ){
    (void)sqlite3BfMiniPageDropClean((BfMiniPage*)pEntry->pPage);
    pBf->nStaleCacheDrop++;
  }
}

/* True while a BF merge replays buffered records into the base tree. */
int sqlite3BfBtreeMerging(BtShared *pBt){
  BfCache *pBf = pBt ? sqlite3PagerGetBfCache(pBt->pPager) : 0;
  return pBf!=0 && pBf->bBypassActive;
}

/* -------------------------------------------------------------------------
** Map-clear for ROLLBACK: discard all BF state for a B-tree
** ----------------------------------------------------------------------- */

static int bfClearOneEntry(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  UNUSED_PARAMETER(pCtx);
  UNUSED_PARAMETER(pgno);
  /* Don't bother calling BfCircularBufferDealloc — the FIFO eviction
  ** will reclaim memory naturally.  Just unlink the pointer. */
  pEntry->locType = BF_LOC_NULL;
  pEntry->pPage   = 0;
  pEntry->pFull   = 0;
  pEntry->bFullStale = 0;
  pEntry->bWantFull = 0;
  return 0;
}

/*
** Clear all BF mini-page state for a B-tree (called on ROLLBACK).
** Stale BFOP_INSERT records from rolled-back transactions must not
** survive; discarding the entire cache for safety is correct.
*/
/*
** Apply a new circular-buffer capacity to a cache that already exists.
**
** PRAGMA bf_cache_size only wrote the global that bfCacheCreate() reads, and
** the cache is built the first time the pager needs a page -- during
** PRAGMA cache_size / journal_mode / the schema load, i.e. ALWAYS before the
** BF pragmas can run.  (They must run after journal_mode, which reopens the
** pager and drops BF settings made earlier, so there is no ordering that
** worked.)  The configured size was therefore never in force: every cache ran
** at the 8 MiB BF_DEFAULT_BUFFER_SIZE while PRAGMA bf_cache_stats faithfully
** reported the 256 MiB that had been asked for.  Measured cost of that on a
** skewed read workload: 34% record hit rate instead of 87%, 2k cached records
** instead of 628k, and 1.2M evictions instead of none.
**
** Resizing means discarding the ring, so every mini-page in it goes too.  That
** is safe only for CLEAN content: BFOP_CACHE/BFOP_PHANTOM records merely
** duplicate the base page, so dropping them costs at most a re-read.  If the
** cache holds buffered writes the base tree does not have yet, refuse and keep
** the current ring -- a smaller-than-requested cache is a performance problem,
** losing a committed row is a correctness one.
**
** Returns SQLITE_OK if the capacity is now in force (including when it already
** was), SQLITE_BUSY if dirty content made the resize unsafe.
*/
int sqlite3BfBtreeResizeCache(Btree *p, u64 newCapacity){
  BfCache *pBf;

  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return SQLITE_OK;   /* not built yet: creation will read the global */
  if( pBf->cb.capacity == newCapacity ) return SQLITE_OK;
  if( pBf->bDirtyInserts || pBf->nDirty ) return SQLITE_BUSY;

  /* Drop every mapping first: the mini-pages they point at live inside the
  ** ring we are about to free. */
  sqlite3BfMapIterate(pBf, bfClearOneEntry, NULL);
  pBf->bDirtyInserts = 0;
  sqlite3BfUnlogListReset(pBf);       /* same reason as the mappings above */
  sqlite3BfCircularBufferDestroy(&pBf->cb);
  return sqlite3BfCircularBufferInit(&pBf->cb, newCapacity);
}

/*
** Apply a new PRAGMA bf_min_record to the cache this connection already has.
**
** The size-class ladder is derived from the base record size, so changing it
** changes every class.  Rebuilding it under live allocations would be unsafe:
** blocks in the free list were filed under the OLD class sizes, so a later
** allocation of a now-larger class could hand back a smaller block.  So this
** does what a resize does -- drop every mapping, reinitialise the ring (which
** rebuilds the free list's copy of the ladder from the global) and rebuild the
** cache's copy.  Refuses while a write is buffered, same as the resize.
*/
int sqlite3BfBtreeSetMinRecord(Btree *p, u32 nMinRecord){
  BfCache *pBf;
  u64 cap;

  if( !p || !p->pBt ) return SQLITE_OK;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return SQLITE_OK;   /* not built yet: creation reads the global */
  if( pBf->bDirtyInserts || pBf->nDirty ) return SQLITE_BUSY;

  cap = pBf->cb.capacity;
  sqlite3BfMapIterate(pBf, bfClearOneEntry, NULL);
  pBf->bDirtyInserts = 0;
  sqlite3BfUnlogListReset(pBf);
  sqlite3BfCircularBufferDestroy(&pBf->cb);
  sqlite3BfInitSizeClasses(pBf->aSizeClass, nMinRecord);
  return sqlite3BfCircularBufferInit(&pBf->cb, cap);
}

/*
** Apply a new PRAGMA bf_copy_on_access to the cache this connection already
** has.  Cheap: the region is a threshold derived from the ring's capacity, so
** nothing has to be dropped or rebuilt.
*/
void sqlite3BfBtreeSetCopyOnAccess(Btree *p, double r){
  BfCache *pBf;
  if( !p || !p->pBt ) return;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return;             /* not built yet: creation reads the global */
  sqlite3BfCircularBufferSetCopyOnAccess(&pBf->cb, r);
}

/* Copy-on-access second chances and the cold records they shed (PRAGMA
** bf_cache_stats).  Read the two together: relocations with nothing shed are
** pure retention cost, which is the shape the reverted 2026-09-15 experiment
** had. */
void sqlite3BfBtreeCopyOnAccessStat(Btree *p, u64 *pnMoved, u64 *pnShed){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pnMoved ) *pnMoved = pBf ? pBf->nCopyOnAccess : 0;
  if( pnShed )  *pnShed  = pBf ? pBf->nCopyOnAccessShed : 0;
}

/*
** Count an insert that only succeeded because sqlite3BfBtreeRelieveEvictStall
** freed the ring for it.  Separate from nDirtyEvictFlush: a flush that frees
** space the retry then fails to use is a flush that bought nothing.
*/
void sqlite3BfBtreeNoteDirtyEvictRetry(BtCursor *pCur){
  BfCache *pBf;
  if( !pCur || !pCur->pBt ) return;
  pBf = btreeGetBfCache(pCur->pBt);
  if( pBf ) pBf->nDirtyEvictRetryOk++;
}

/*
** Flush-capable dirty eviction counters (M1).  nFlush and nRefused together
** answer the question the differential oracles structurally cannot: whether the
** mechanism ever executes.  Both zero means it never fired -- at the default
** ring size nothing evicts, so that is the expected reading outside the
** small-ring oracle, and it is a finding rather than a pass.
*/
void sqlite3BfBtreeDirtyEvictStat(Btree *p, u64 *pnFlush, u64 *pnRetryOk,
                                  u64 *pnRefused, u64 *pnSeen){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pnFlush )   *pnFlush   = pBf ? pBf->nDirtyEvictFlush : 0;
  if( pnRetryOk ) *pnRetryOk = pBf ? pBf->nDirtyEvictRetryOk : 0;
  if( pnRefused ) *pnRefused = pBf ? pBf->nDirtyEvictRefused : 0;
  if( pnSeen )    *pnSeen    = pBf ? pBf->nEvictStallSeen : 0;
}

/* Cold cache records shed by size upgrades -- the frequent copy, and the one
** that actually returns ring space.  Read it beside `upgrades`. */
/* D1 replay-ordering counters, in the order of the stats rows. */
void sqlite3BfBtreeReplayStat(Btree *p, u64 *aOut){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  aOut[0] = pBf ? pBf->nReplayApplied : 0;
  aOut[1] = pBf ? pBf->nReplaySuperseded : 0;
  aOut[2] = pBf ? pBf->nReplayTorn : 0;
  aOut[3] = pBf ? pBf->nReplayDropped : 0;
  aOut[4] = pBf ? pBf->nRollbackRehydrate : 0;
  aOut[6] = pBf ? pBf->nSnapshotRehydrate : 0;
  aOut[7] = pBf ? pBf->nRingGrow : 0;
  aOut[8] = pBf ? pBf->nRingPeak : 0;
  aOut[9] = pBf ? pBf->nSnapshotIncr : 0;
  aOut[10] = pBf ? pBf->nSnapshotIncrPages : 0;
  aOut[11] = pBf ? pBf->nDirtyBalance : 0;
  aOut[12] = pBf ? pBf->nLeafMerge : 0;
  aOut[13] = pBf ? pBf->nLeafMergeEscalate : 0;
  aOut[14] = pBf ? pBf->nConcValidate : 0;
  aOut[15] = pBf ? pBf->nConcConflict : 0;
  aOut[16] = pBf ? pBf->nConcOps : 0;
  aOut[17] = pBf ? pBf->nConcNoFit : 0;
  aOut[18] = pBf ? pBf->nRollbackIncr : 0;
  aOut[19] = pBf ? pBf->nEscalateTable : 0;
  aOut[5] = pBf ? pBf->nClearLogged : 0;
  aOut[20] = pBf ? pBf->nRegionCkpt : 0;
  aOut[21] = pBf ? pBf->nRegionCompact : 0;
  aOut[22] = pBf ? pBf->nRegionPages : 0;
  aOut[23] = pBf ? pBf->nRegionSeed : 0;
  aOut[24] = pBf ? pBf->nRegionCross : 0;
  aOut[25] = pBf ? pBf->nDiscardCarry : 0;
  aOut[26] = pBf ? pBf->nOwnMoved : 0;
}

void sqlite3BfBtreeUpgradeShedStat(Btree *p, u64 *pnShed){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pnShed ) *pnShed = pBf ? pBf->nUpgradeShed : 0;
}

void sqlite3BfBtreeSeekStat(Btree *p, u64 *pnServed, u64 *pnLeaf){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  *pnServed = pBf ? pBf->nSeekServed : 0;
  *pnLeaf = pBf ? pBf->nSeekLeaf : 0;
}

void sqlite3BfBtreeUpdateStat(Btree *p, u64 *aOut){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  aOut[0] = pBf ? pBf->nBufferedUpdates : 0;
  aOut[1] = pBf ? pBf->nUpdateFallbacks : 0;
  aOut[2] = pBf ? pBf->nShadowServes : 0;
  aOut[3] = pBf ? pBf->nBlindInserts : 0;
  aOut[4] = pBf ? pBf->nBlindNoLeaf : 0;
  aOut[5] = pBf ? pBf->nBlindRefused : 0;
  aOut[6] = pBf ? pBf->nProbeMemo : 0;
  aOut[7] = pBf ? pBf->nFullCreate : 0;
  aOut[8] = pBf ? pBf->nFullRead : 0;
  aOut[9] = pBf ? pBf->nFullDrop : 0;
  aOut[10] = pBf ? pBf->nFullEvict : 0;
  aOut[11] = pBf ? pBf->nScanLeaves : 0;
  aOut[12] = pBf ? pBf->nScanPromote : 0;
  aOut[13] = pBf ? pBf->nEvictBatches : 0;
  aOut[14] = pBf ? pBf->nEvictBytes : 0;
  aOut[15] = pBf ? pBf->nCoaAttempt : 0;
  aOut[16] = pBf ? pBf->nCoaAllocFail : 0;
  aOut[17] = pBf ? pBf->nCoaFullAttempt : 0;
  aOut[18] = pBf ? pBf->nCoaFullAllocFail : 0;
  aOut[19] = pBf ? pBf->nPoolLeafDiscard : 0;
  aOut[20] = pBf ? (u64)sqlite3BfCacheRetainedPages(pBf) : 0;
  aOut[21] = pBf ? pBf->nAllocFail : 0;
  aOut[22] = pBf ? (u64)pBf->nDirtyPg : 0;
  aOut[23] = pBf ? pBf->nMiniCap : 0;
  aOut[24] = pBf ? pBf->nAdaptiveFull : 0;
  aOut[25] = pBf ? pBf->nWriteServed : 0;
  aOut[26] = pBf ? pBf->nWriteServedUpd : 0;
  aOut[27] = pBf ? pBf->nWriteServedDel : 0;
  aOut[28] = pBf ? pBf->nWriteServedMat : 0;
  aOut[29] = pBf ? pBf->nFullWant : 0;
  aOut[30] = pBf ? pBf->nFullWrite : 0;
  aOut[31] = pBf ? pBf->nFullRefresh : 0;
}

/*
** M2a: "released clean" means "equal to what the pager reads back" except in one
** window.  A full rollback empties this cache, then releases the open cursors'
** pages, and only then restores the database -- so a leaf the transaction had
** SPILLED is released clean with uncommitted content in between.  In WAL mode
** the rebuild after the rollback hid the copy; in the rollback-journal modes it
** was served to every later reader (bench/gen_write_full_stress.py seed 11).
*/
void sqlite3BfBtreeHoldCapture(Btree *p, int bHold){
  BfCache *pBf = p && p->pBt ? sqlite3PagerGetBfCache(p->pBt->pPager) : 0;
  if( pBf ) pBf->bNoCapture = (u8)bHold;
}

void sqlite3BfBtreeClearCache(Btree *p){
  BfCache *pBf;
  if( !p || !p->pBt ) return;
  pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( !pBf ) return;
  sqlite3BfMapIterate(pBf, bfClearOneEntry, NULL);
  pBf->bDirtyInserts = 0;  /* rolled-back inserts discarded */
  /* D3b: a rollback can un-allocate a page without freePage2 ever seeing it,
  ** and the next allocation may make it an interior page. */
  sqlite3BfLeafBitClearFrom(pBf, 0);
  sqlite3BfUnlogListReset(pBf);   /* the pages it named no longer exist */
  /* NOT the flushed-leaf list: a SAVEPOINT rollback also lands here, and the
  ** flushes it recorded before the savepoint opened are still in base pages
  ** the savepoint does not revert, so their CLEARs must still be logged.
  ** Dropping them let a later page-path write of the same row reach the log
  ** with no CLEAR ahead of it, and the next ROLLBACK's replay resurrected
  ** the pre-flush value.  Only a whole-transaction rollback resets the list
  ** (sqlite3BfBtreeRollbackRehydrate). */
}

#if defined(SQLITE_BF_INSERT_BUFFERING)
/* Mark every dirty record logged: used right after a replay of ops that are all
** still in the WAL, so the next commit does not write them a second time. */
static int bfMarkLoggedCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfMiniPage *pMini;
  int i, n;
  UNUSED_PARAMETER(pCtx);
  if( pgno<=1 || pEntry->locType!=BF_LOC_MINI ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( !pMini ) return 0;
  n = sqlite3BfMiniPageCount(pMini);
  for(i=0; i<n; i++){
    if( sqlite3BfMiniPageDirtyUnloggedAt(pMini, i, 0, 0, 0, 0, 0) ){
      sqlite3BfMiniPageMarkLoggedAt(pMini, i);
    }
  }
  pMini->flags &= ~BF_MINI_F_UNLOGGED;
  return 0;
}

/*
** Full-transaction ROLLBACK in WAL mode (D1).
**
** Emptying the cache, which is all sqlite3BfBtreeClearCache does, was right in
** Phase 1, when the cache only ever duplicated base pages.  Since Phase 2 a
** COMMITTED record lives in its mini-page and its WAL record frame until a
** checkpoint materialises it, so every ROLLBACK -- including BEGIN;ROLLBACK
** with no writes, a failed COMMIT, and an autocommit statement that fails a
** constraint -- silently discarded committed rows: invisible at once, and gone
** for good at the next clean close, whose checkpoint materialises the now-empty
** cache and resets the log.
**
** The rolled-back transaction may have changed the mini-pages in any way (new
** records, overwritten committed ones, flushes that marked committed records
** clean in base pages the rollback just reverted), and nothing records what
** they held before it.  The log does.  So: empty the cache, then rebuild its
** committed dirty state from the three places committed records live, in log
** order:
**
**   1. the WAL's record ops, minus those a newer page image supersedes;
**   2. payloads staged in THIS transaction by a mid-transaction flush -- earlier
**      commits' group batches, which the rollback would otherwise free unwritten;
**   3. the open group-commit batch, still in memory.
**
** (2) and (3) move into the group's CARRY (see struct BfGroup), which later
** rollbacks replay again and the next staging point writes ahead of the open
** batch.  Rebuilt records are then marked logged -- each is in the WAL or the
** carry -- unless the rollback discarded WAL frames that carried some of them.
** apStage is consumed in every case.
*/
static int bfRehydrateFromLog(Btree *p, u8 **apStage, int nStage);
int sqlite3BfBtreeRollbackRehydrate(Btree *p, u8 **apStage, int nStage){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf ) pBf->nRollbackRehydrate++;
  return bfRehydrateFromLog(p, apStage, nStage);
}

/*
** A new read snapshot that another connection produced (2026-10-12).  Every
** connection has its OWN record cache (owner decision 2026-10-12), so when the
** pager reset its page cache because the WAL moved, this cache is just as
** stale: clean records may describe rows since updated or deleted, and the
** records an earlier snapshot replayed are now in base pages wherever a later
** commit's CLEAR says so.  pager_reset never touched mini-pages, so a reader
** kept serving both (bench/mconn_oracle.c: count(*) 1515 vs 1512, keys emitted
** twice by the merge scan).  Rebuild from the log exactly as a full rollback
** does: empty, replay the WAL's committed record ops (sqlite3WalBfCatchUp has
** made the index cover this snapshot), re-add this connection's own deferred
** batches, mark logged.  Stock SQLite discards its whole page cache at the same
** moment, so the cost is the same shape.
**
** Deferred commit (bf_deferred_commit>1) with more than one WRITING connection
** is not supported: a connection's deferred records are replayed after newer
** ops of another writer.  Single writer + N readers is the supported model.
*/
int sqlite3BfBtreeSnapshotRehydrate(Btree *p){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 ) return SQLITE_OK;
  pBf->nSnapshotRehydrate++;
  return bfRehydrateFromLog(p, 0, 0);
}

/*
** Incremental invalidation (2026-10-12): the cheap path to the same result as
** sqlite3BfBtreeSnapshotRehydrate.
**
** Dropping the whole record cache because another connection committed made
** every reader start cold after every foreign commit -- one writer committing
** a row at a time left N readers each re-reading their working set from disk.
** Stock SQLite does the same with its page cache, but stock has the OS page
** cache behind it; our benchmarks run direct I/O, and the record cache is the
** whole point.  So drop only what changed.  A leaf's cached state is two
** things, and the log names every change to either:
**
**   - clean records and full pages copy its BASE image, which changes only by
**     a page frame for it (the WAL is the only way to change a page);
**   - buffered records are its ops after the last CLEAR, which change only by
**     a record op (or CLEAR) logged for it.
**
** sqlite3WalBfCatchUp lists both kinds of pgno while it reads the new frames.
** Each listed leaf is dropped and its committed ops replayed -- exactly what
** the full rebuild does for it -- and every other leaf is left as it is, which
** is exactly what the full rebuild would rebuild it to.
**
** Falls back to the full rebuild when that equivalence is not established:
** the list does not cover exactly (old snapshot, new snapshot] (a log restart
** overwrote frames this connection never read, the list overflowed, the file
** shrank), this connection holds committed records the log does not (a
** deferred-commit carry or open batch, unlogged records), or the replay could
** not fit.  Ablation: SQLITE_BF_NO_INCR_INVALIDATE.
*/
static int bfSortPgno(const void *a, const void *b){
  u32 x = *(const u32*)a, y = *(const u32*)b;
  return x<y ? -1 : x>y;
}
/*
** C3 key set for an incremental replay: a growable, then sorted and
** de-duplicated, array of (root, key).
*/
typedef struct BfKeySet BfKeySet;
struct BfKeySet { BfKeyRef *a; int n, nAlloc; int bOom; };
static void bfKeySetAdd(BfKeySet *ks, u32 root, const u8 *pKey){
  if( ks->bOom ) return;
  if( ks->n>=ks->nAlloc ){
    int nNew = ks->nAlloc ? ks->nAlloc*2 : 64;
    BfKeyRef *aNew = (BfKeyRef*)sqlite3_realloc64(ks->a, (u64)nNew*sizeof(BfKeyRef));
    if( aNew==0 ){ ks->bOom = 1; return; }
    ks->a = aNew;
    ks->nAlloc = nNew;
  }
  ks->a[ks->n].root = root;
  memcpy(ks->a[ks->n].aKey, pKey, 8);
  ks->n++;
}
static int bfKeyRefCmp(const void *a, const void *b){
  const BfKeyRef *x = (const BfKeyRef*)a, *y = (const BfKeyRef*)b;
  if( x->root!=y->root ) return x->root<y->root ? -1 : 1;
  return memcmp(x->aKey, y->aKey, 8);
}
static void bfKeySetSort(BfKeySet *ks){
  int i, j;
  if( ks->n<2 ) return;
  qsort(ks->a, (size_t)ks->n, sizeof(BfKeyRef), bfKeyRefCmp);
  for(i=1, j=1; i<ks->n; i++){
    if( bfKeyRefCmp(&ks->a[i], &ks->a[j-1])!=0 ) ks->a[j++] = ks->a[i];
  }
  ks->n = j;
}
typedef struct BfRangeCtx BfRangeCtx;
struct BfRangeCtx { BfKeySet *ks; const BfKeyRange *aR; int nR; };
static int bfKeyInRangeCallback(void *pCtx, u32 root, const u8 *pKey){
  BfRangeCtx *c = (BfRangeCtx*)pCtx;
  int i;
  for(i=0; i<c->nR; i++){
    const BfKeyRange *r = &c->aR[i];
    if( r->root==root && memcmp(pKey, r->lo, 8)>=0 && memcmp(pKey, r->hi, 8)<=0 ){
      bfKeySetAdd(c->ks, root, pKey);
      break;
    }
  }
  return BFWAL_OK;
}
static u32 bfLeafForKeyCb(void *pArg, u32 root, const u8 *pKey, int *pRc){
  return sqlite3BfLeafForKey(pArg, root, pKey, pRc);
}

/*
** C3 (2026-10-18): incremental replay, by key.  The leaves aPg[0..nPg) are
** dropped (mini-page, full page, leaf bit, X1 tallies) after collecting the key
** of every record they held; those keys, plus aKey[0..nKey), plus every key of
** the log index inside one of the ranges aRange[0..nRange), are then replayed
** from the log (sqlite3BfCacheReplayKeys): each retracted wherever it is cached
** and rewritten from its last uncovered op on the leaf that holds it now.
** Exactly what the full rebuild produces for those keys, and nothing else
** changed.  The replayed records are all in the committed log, so they are
** marked logged.  SQLITE_FULL: the replay did not fit (the caller rebuilds in
** full, which can resize the ring).
*/
/*
** Leaves the incremental replay must drop although the change did not write
** them (2026-10-25).  A balance moves keys off a leaf it does not rewrite:
** balance_nonroot frees a leaf after copying its cells to a sibling, and a
** freed page is not written -- only the sibling and the parent are.  The
** freed leaf's mini-page kept its dirty records, which the merge scan then
** returned beside the rows the sibling now holds: a reader saw keys twice
** (mconn_oracle seed 6; SQLITE_BF_AUDIT: "dirty record stranded under a leaf
** that does not own the key").  Ownership is a contiguous key range, so a
** mini-page whose first and last keys its leaf still owns is in place.
**
** Also dropped: a leaf with a dirty record inside one of the ranges aRange,
** which say "every op of these keys is now in the base pages".  Replay
** retracts the keys it can name, and it names a range's keys from the record
** index.  But when crossing a log restart the region's KILLs drop those ops
** from the index first (bfRegionCrossGen), so the range named nothing and a
** cached record of a key deleted and merged meanwhile survived: a reader
** counted a deleted row (mconn_oracle seed 18, 8 readers, small ring).  Clean
** records are not checked: a stranded clean record is never served (merge
** scans skip clean records, and a lookup goes to the owning leaf), and a reused
** page is written, so it is dropped as touched.
*/
typedef struct BfOwnCtx BfOwnCtx;
struct BfOwnCtx {
  Btree *p;
  const u32 *aPg; int nPg;     /* leaves already being dropped (unsorted) */
  const BfKeyRange *aRange; int nRange;
  u32 *aOut; int nOut, nAlloc; /* leaves found misplaced */
  int rc;
};
static int bfOwnAdd(BfOwnCtx *c, u32 pgno){
  if( c->nOut>=c->nAlloc ){
    int nNew = c->nAlloc ? c->nAlloc*2 : 16;
    u32 *aNew = (u32*)sqlite3_realloc64(c->aOut, (u64)nNew*sizeof(u32));
    if( aNew==0 ){ c->rc = SQLITE_NOMEM_BKPT; return 1; }
    c->aOut = aNew;
    c->nAlloc = nNew;
  }
  c->aOut[c->nOut++] = pgno;
  return 0;
}
static int bfOwnCheckCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfOwnCtx *c = (BfOwnCtx*)pCtx;
  BfMiniPage *pMini;
  const u8 *pK; int nK, nV, n, i, j;
  u8 op;
  if( pgno<=1 || pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( pMini->rootPgno<=1 || !sqlite3BfMiniPageIsDirty(pMini) ) return 0;
  for(i=0; i<c->nPg; i++) if( c->aPg[i]==pgno ) return 0;
  for(i=0; i<c->nOut; i++) if( c->aOut[i]==pgno ) return 0;  /* list dupes */
  n = sqlite3BfMiniPageCount(pMini);
  if( c->nRange>0 ){
    int r, bHit = 0;
    for(j=0; j<n && !bHit; j++){
      if( !sqlite3BfMiniPageAt(pMini, j, &pK, &nK, 0, &nV, &op) || nK!=8 ) continue;
      if( op!=BFOP_INSERT && op!=BFOP_DELETE ) continue;
      for(r=0; r<c->nRange; r++){
        const BfKeyRange *R = &c->aRange[r];
        if( R->root==pMini->rootPgno
         && memcmp(pK, R->lo, 8)>=0 && memcmp(pK, R->hi, 8)<=0 ){
          bHit = 1;
          break;
        }
      }
    }
    if( bHit ) return bfOwnAdd(c, pgno);
  }
  for(j=0; j<2 && n>0; j++){
    u32 own;
    if( !sqlite3BfMiniPageAt(pMini, j ? n-1 : 0, &pK, &nK, 0, &nV, &op) || nK!=8 ){
      continue;
    }
    own = sqlite3BfLeafForKey(c->p->pBt, pMini->rootPgno, pK, &c->rc);
    if( c->rc!=SQLITE_OK ) return 1;
    if( own!=pgno ) return bfOwnAdd(c, pgno);
  }
  return 0;
}

static int bfDropReplayPages(BfCache *pBf, Btree *p, const u32 *aPg, int nPg,
                             const BfKeyRef *aKey, int nKey,
                             const BfKeyRange *aRange, int nRange);
static int bfDropReplay(BfCache *pBf, Btree *p, const u32 *aPg, int nPg,
                        const BfKeyRef *aKey, int nKey,
                        const BfKeyRange *aRange, int nRange){
  BfOwnCtx c;
  int rc;
  memset(&c, 0, sizeof(c));
  c.p = p; c.aPg = aPg; c.nPg = nPg;
  c.aRange = aRange; c.nRange = nRange;
  if( sqlite3BfDirtyListIterate(pBf, bfOwnCheckCallback, &c) ){
    sqlite3BfMapIterate(pBf, bfOwnCheckCallback, &c);    /* list overflowed */
  }
  if( c.rc!=SQLITE_OK ){
    sqlite3_free(c.aOut);
    return c.rc==SQLITE_NOMEM ? SQLITE_FULL : c.rc;    /* FULL: rebuild */
  }
  if( c.nOut==0 ){
    rc = bfDropReplayPages(pBf, p, aPg, nPg, aKey, nKey, aRange, nRange);
  }else{
    u32 *aAll = (u32*)sqlite3_malloc64(sizeof(u32)*(u64)(nPg+c.nOut));
    if( aAll==0 ){
      rc = SQLITE_FULL;
    }else{
      if( nPg>0 ) memcpy(aAll, aPg, sizeof(u32)*(size_t)nPg);
      memcpy(&aAll[nPg], c.aOut, sizeof(u32)*(size_t)c.nOut);
      pBf->nOwnMoved += (u64)c.nOut;
      rc = bfDropReplayPages(pBf, p, aAll, nPg+c.nOut, aKey, nKey, aRange, nRange);
      sqlite3_free(aAll);
    }
  }
  sqlite3_free(c.aOut);
  return rc;
}

static int bfDropReplayPages(BfCache *pBf, Btree *p, const u32 *aPg, int nPg,
                             const BfKeyRef *aKey, int nKey,
                             const BfKeyRange *aRange, int nRange){
  Pager *pPager = p->pBt->pPager;
  BfKeySet ks;
  u64 nDropBefore;
  int i, rc;
  memset(&ks, 0, sizeof(ks));
  for(i=0; i<nKey; i++) bfKeySetAdd(&ks, aKey[i].root, aKey[i].aKey);
  if( nRange>0 ){
    BfRangeCtx rc2;
    rc2.ks = &ks; rc2.aR = aRange; rc2.nR = nRange;
    sqlite3BfWalIndexForEachKey(sqlite3PagerBfWalIndex(pPager),
                                bfKeyInRangeCallback, &rc2);
  }
  for(i=0; i<nPg; i++){
    BfMapEntry *pEntry;
    sqlite3BfLeafBitClear(pBf, aPg[i]);    /* a page frame may make it interior */
    sqlite3BfFullPageDrop(pBf, aPg[i]);
    pEntry = sqlite3BfMapLookup(pBf, aPg[i]);
    if( pEntry ){
      pEntry->nAdHit = 0;
      pEntry->nAdMiss = 0;
      if( pEntry->locType==BF_LOC_MINI ){
        BfMiniPage *pMini = (BfMiniPage*)pEntry->pPage;
        if( pMini ){
          int k, nRec = sqlite3BfMiniPageCount(pMini);
          for(k=0; k<nRec; k++){
            const u8 *pK; int nK, nV; u8 op;
            if( sqlite3BfMiniPageAt(pMini, k, &pK, &nK, 0, &nV, &op) && nK==8 ){
              bfKeySetAdd(&ks, pMini->rootPgno, pK);
            }
          }
        }
        pEntry->locType = BF_LOC_NULL;     /* slab becomes an orphan */
        pEntry->pPage = 0;
      }
    }
  }
  if( ks.bOom ){ sqlite3_free(ks.a); return SQLITE_FULL; }  /* rebuild in full */
  bfKeySetSort(&ks);
  nDropBefore = pBf->nReplayDropped;
  rc = sqlite3PagerBfReplayKeys(pPager, pBf, ks.a, ks.n, bfLeafForKeyCb, p->pBt);
  sqlite3_free(ks.a);
  if( rc==SQLITE_OK && pBf->nReplayDropped!=nDropBefore ){
    pBf->nReplayDropped = nDropBefore;
    return SQLITE_FULL;
  }
  if( rc==SQLITE_OK ){
    /* Every record replay wrote is in the committed log: none of it is this
    ** connection's to log. */
    if( sqlite3BfUnlogListIterate(pBf, bfMarkLoggedCallback, 0) ){
      sqlite3BfMapIterate(pBf, bfMarkLoggedCallback, 0);
    }
    sqlite3BfUnlogListReset(pBf);
  }
  return rc;
}

/* C4d: the incremental drop-and-replay, for the cross-generation step. */
int bfDropReplayPublic(BfCache *pBf, Btree *p, const u32 *aPg, int nPg,
                       const BfKeyRef *aKey, int nKey,
                       const BfKeyRange *aRange, int nRange){
  return bfDropReplay(pBf, p, aPg, nPg, aKey, nKey, aRange, nRange);
}

int sqlite3BfBtreeSnapshotAdvance(Btree *p){
#ifndef SQLITE_BF_NO_INCR_INVALIDATE
  BfCache *pBf = 0;
  Pager *pPager;
  BfGroup *g;
  u32 *aTouch = 0, *aPg;
  int nTouch = 0, nPg, i;
  int rc;
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 ) return SQLITE_OK;
  pPager = p->pBt->pPager;
  g = (BfGroup*)pBf->pGroupCommit;
  if( !pBf->bSnapSeen
   || (g && (g->nCarry>0 || g->nOpen>0))
   || pBf->nUnlogPg>0 || pBf->bUnlogOverflow
   || p->pBt->pCursor!=0
   || !sqlite3PagerBfTouched(pPager, pBf->aSnapSeen, &aTouch, &nTouch) ){
    return sqlite3BfBtreeSnapshotRehydrate(p);
  }
  aPg = 0;
  nPg = 0;
  if( nTouch>0 ){
    aPg = (u32*)sqlite3_malloc64(sizeof(u32)*(u64)nTouch);
    if( aPg==0 ) return sqlite3BfBtreeSnapshotRehydrate(p);
    memcpy(aPg, aTouch, sizeof(u32)*(size_t)nTouch);
    qsort(aPg, (size_t)nTouch, sizeof(u32), bfSortPgno);
    for(i=0; i<nTouch; i++){
      if( nPg==0 || aPg[nPg-1]!=aPg[i] ) aPg[nPg++] = aPg[i];
    }
  }
  {
    BfKeyRef *aKey = 0; BfKeyRange *aRange = 0;
    int nKey = 0, nRange = 0;
    sqlite3PagerBfTouchedKeys(pPager, &aKey, &nKey, &aRange, &nRange);
    rc = bfDropReplay(pBf, p, aPg, nPg, aKey, nKey, aRange, nRange);
  }
  if( rc==SQLITE_FULL ){
    /* Did not fit beside what the cache already holds: the full rebuild can
    ** resize the ring, and fails loudly if even that is not enough. */
    sqlite3_free(aPg);
    return sqlite3BfBtreeSnapshotRehydrate(p);
  }
  if( rc==SQLITE_OK ){
    pBf->nSnapshotIncr++;
    pBf->nSnapshotIncrPages += (u64)nPg;
#ifdef SQLITE_BF_AUDIT
    sqlite3BfAudit(p, "snapshot-incremental");
#endif
  }
  sqlite3_free(aPg);
  return rc;
#else
  return sqlite3BfBtreeSnapshotRehydrate(p);
#endif
}

/*
** C2a (2026-10-17): a whole-transaction ROLLBACK by dropping and replaying only
** what the transaction touched -- design P3 ("rollback = discard"), for a cache
** that is already private to its connection.
**
** The full rebuild (bfRehydrateFromLog) empties the cache and replays every
** committed op in the log, on every rollback; under BEGIN CONCURRENT every
** refused commit pays it.  But a write transaction changes the cache only at:
**   - leaves it wrote records to (sqlite3BfRecordWrite: buffered writes, and
**     clean records cached from pages it was modifying) -- BfCache.aTxnPg;
**   - pages it modified, whose cached copies (clean records, full pages) the
**     pager rollback has just made stale -- aDirty, the pager's dirty pages;
**   - leaves it merged into base (aFlushed), whose records it marked clean.
** Every other leaf holds what the rebuild would rebuild: committed records of
** this snapshot.  So drop and replay those leaves (bfDropReplay), exactly as
** incremental invalidation does for another connection's commits.
**
** sqlite3BfBtreeRollbackCanIncr decides BEFORE the pager rollback, because
** the full path empties the cache first.  Returns 1 when done (*pRc set), 0
** when the equivalence is not established and the caller must rebuild in full: the touch list overflowed or could not
** grow, a flush ran out of memory, the transaction spilled pages to the log
** (they leave the dirty list), the rollback left record ops past the log end,
** a group-commit carry, open batch or staged payload exists, or the replay did
** not fit.  Ablation: SQLITE_BF_NO_INCR_ROLLBACK.
*/
int sqlite3BfBtreeRollbackCanIncr(Btree *p, int nStage){
#if !defined(SQLITE_BF_NO_INCR_ROLLBACK) && !defined(SQLITE_BF_NO_INCR_INVALIDATE)
  BfCache *pBf = 0;
  BfGroup *g;
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 ) return 0;
  g = (BfGroup*)pBf->pGroupCommit;
  return pBf->bTxnTrack && !pBf->bTxnOverflow && !pBf->bFlushedOom
      && pBf->rcFlush==SQLITE_OK
      && !pBf->bUnlogOverflow
      && nStage==0 && !(g && (g->nCarry>0 || g->nOpen>0))
      && sqlite3PagerBfSpillCount(p->pBt->pPager)==pBf->nTxnSpill0;
#else
  UNUSED_PARAMETER(p); UNUSED_PARAMETER(nStage);
  return 0;
#endif
}
int sqlite3BfBtreeRollbackIncremental(Btree *p, const u32 *aDirty, int nDirty,
                                      int nStage, int *pRc){
#if !defined(SQLITE_BF_NO_INCR_ROLLBACK) && !defined(SQLITE_BF_NO_INCR_INVALIDATE)
  BfCache *pBf = 0;
  Pager *pPager;
  u32 *aPg;
  int nAll, nPg = 0, i, rc;
  *pRc = SQLITE_OK;
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 ) return 0;
  pPager = p->pBt->pPager;
  /* The caller checked sqlite3BfBtreeRollbackCanIncr before the pager
  ** rollback (and so kept the cache); what only the rollback can tell: */
  if( (aDirty==0 && nDirty>0) || !sqlite3PagerBfPruneClean(pPager) ){
    return 0;
  }
  nAll = pBf->nTxnPg + nDirty + pBf->nFlushed;
  aPg = (u32*)sqlite3_malloc64(sizeof(u32)*(u64)(nAll+1)
                               + sizeof(BfKeyRange)*(u64)(pBf->nFlushed+1));
  if( aPg==0 ) return 0;
  nAll = 0;
  for(i=0; i<pBf->nTxnPg; i++) aPg[nAll++] = pBf->aTxnPg[i];
  for(i=0; i<nDirty; i++) aPg[nAll++] = aDirty[i];
  for(i=0; i<pBf->nFlushed; i++) aPg[nAll++] = pBf->aFlushed[i].leaf;
  qsort(aPg, (size_t)nAll, sizeof(u32), bfSortPgno);
  for(i=0; i<nAll; i++){
    if( aPg[i]<=1 ) continue;
    if( nPg==0 || aPg[nPg-1]!=aPg[i] ) aPg[nPg++] = aPg[i];
  }
  {
    /* C3: the keys this transaction merged into base pages the rollback just
    ** reverted -- their records were marked clean, and a later balance may
    ** have dropped them from the cache altogether -- come back from the log
    ** by range. */
    BfKeyRange *aR = (BfKeyRange*)&aPg[nAll+1];
    for(i=0; i<pBf->nFlushed; i++){
      aR[i].root = pBf->aFlushed[i].root;
      memcpy(aR[i].lo, pBf->aFlushed[i].lo, 8);
      memcpy(aR[i].hi, pBf->aFlushed[i].hi, 8);
    }
    rc = bfDropReplay(pBf, p, aPg, nPg, 0, 0, aR, pBf->nFlushed);
  }
  sqlite3_free(aPg);
  if( rc==SQLITE_FULL ) return 0;
  pBf->nFlushed = 0;         /* every flush of this txn was rolled back too */
  pBf->bFlushedOom = 0;
  if( rc==SQLITE_OK ) pBf->nRollbackIncr++;
#ifdef SQLITE_BF_AUDIT
  if( rc==SQLITE_OK ) sqlite3BfAudit(p, "rollback-incremental");
#endif
  *pRc = rc;
  return 1;
#else
  UNUSED_PARAMETER(p); UNUSED_PARAMETER(aDirty); UNUSED_PARAMETER(nDirty);
  UNUSED_PARAMETER(nStage);
  *pRc = SQLITE_OK;
  return 0;
#endif
}

/* C2a: the write transaction's touch list (sqlite3BfBtreeRollbackIncremental). */
void sqlite3BfTxnBegin(BtShared *pBt){
  BfCache *pBf = sqlite3PagerGetBfCache(pBt->pPager);
  if( pBf==0 ) return;
  pBf->bTxnTrack = 1;
  pBf->bTxnOverflow = 0;
  pBf->nTxnPg = 0;
  pBf->nTxnSpill0 = sqlite3PagerBfSpillCount(pBt->pPager);
}
void sqlite3BfTxnEnd(BtShared *pBt){
  BfCache *pBf = sqlite3PagerGetBfCache(pBt->pPager);
  if( pBf==0 ) return;
  pBf->bTxnTrack = 0;
  pBf->nTxnPg = 0;
}

/*
** Rollback with discarded frames (2026-10-24).  A mid-transaction spill writes
** the deferred-commit batches staged so far -- COMMITTED records -- into WAL
** frames of the transaction, and its ROLLBACK discards those frames.  The
** index still holds their ops (sqlite3WalUndo defers the prune), and the
** rebuild below replays them, but into the cache only: dirty and unlogged,
** for the next commit to log.  Any full rebuild before that commit -- the
** snapshot rebuild of the next read transaction, which re-adds only the
** carry -- lost them (bench/difftest.py, group8, gen_fullpage_stress seed
** 312: two acknowledged autocommit writes gone after
**   BEGIN; INSERT ...; SAVEPOINT s; UPDATE <spills>; ROLLBACK;).
** So they join the carry, ahead of it: they were staged before anything now
** carried, stage, or open batch.  Ablation: SQLITE_BF_NO_DISCARD_CARRY.
*/
#ifndef SQLITE_BF_NO_DISCARD_CARRY
typedef struct BfDiscardCtx BfDiscardCtx;
struct BfDiscardCtx {
  BfGroup    *g;
  u8        **ap;       /* finished batches, in order */
  int         n, nAlloc;
  u8         *aCur;     /* batch being filled (szPage bytes) */
  BfWalBatch  b;
  int         rc;
  u64         nOp;
};
static int bfDiscardFlush(BfDiscardCtx *c){
  if( c->aCur==0 || c->b.nRec==0 ) return SQLITE_OK;
  sqlite3BfWalBatchFinish(&c->b);
  if( c->n>=c->nAlloc ){
    int nNew = c->nAlloc ? c->nAlloc*2 : 4;
    u8 **ap = (u8**)sqlite3_realloc64(c->ap, (u64)nNew*sizeof(u8*));
    if( ap==0 ) return SQLITE_NOMEM_BKPT;
    c->ap = ap;
    c->nAlloc = nNew;
  }
  c->ap[c->n++] = c->aCur;
  c->aCur = 0;
  return SQLITE_OK;
}
static int bfDiscardRec(void *pCtx, const BfWalRec *pRec){
  BfDiscardCtx *c = (BfDiscardCtx*)pCtx;
  int k;
  for(k=0; k<2; k++){
    if( c->aCur==0 ){
      c->aCur = (u8*)sqlite3_malloc(c->g->szPage);
      if( c->aCur==0 ){ c->rc = SQLITE_NOMEM_BKPT; return BFWAL_NOMEM; }
      sqlite3BfWalBatchInit(&c->b, c->aCur, c->g->szPage);
    }
    if( sqlite3BfWalBatchAppend(&c->b, pRec)==BFWAL_OK ){
      c->nOp++;
      return BFWAL_OK;
    }
    if( c->b.nRec==0 ) break;           /* does not fit an empty batch */
    c->rc = bfDiscardFlush(c);
    if( c->rc ) return BFWAL_NOMEM;
  }
  c->rc = SQLITE_CORRUPT_BKPT;
  return BFWAL_CORRUPT;
}
#endif /* SQLITE_BF_NO_DISCARD_CARRY */
/* Returns 1 if the rollback discarded frames and every op they carried is now
** in the carry. */
static int bfCarryDiscarded(BfCache *pBf, Btree *p, int *pRc){
#ifndef SQLITE_BF_NO_DISCARD_CARRY
  BfDiscardCtx c;
  int rc, i, bAny;
  memset(&c, 0, sizeof(c));
  c.g = (BfGroup*)pBf->pGroupCommit;
  if( c.g==0 ){
    c.g = bfGroupGet(pBf, pBf->szPage);
    if( c.g==0 ){ *pRc = SQLITE_NOMEM_BKPT; return 0; }
  }
  bAny = sqlite3PagerBfForEachDiscarded(p->pBt->pPager, bfDiscardRec, &c, &rc);
  if( rc==SQLITE_OK && c.rc ) rc = c.rc;
  if( rc==SQLITE_OK ) rc = bfDiscardFlush(&c);
  if( rc==SQLITE_OK && c.n>0 ){
    /* Prepend: older than everything carried now. */
    BfGroup *g = c.g;
    if( g->nCarry+c.n>g->nCarryAlloc ){
      int nNew = g->nCarry+c.n+4;
      u8 **ap = (u8**)sqlite3_realloc64(g->apCarry, (u64)nNew*sizeof(u8*));
      if( ap==0 ){
        rc = SQLITE_NOMEM_BKPT;
      }else{
        g->apCarry = ap;
        g->nCarryAlloc = nNew;
      }
    }
    if( rc==SQLITE_OK ){
      memmove(&g->apCarry[c.n], g->apCarry, sizeof(u8*)*(size_t)g->nCarry);
      memcpy(g->apCarry, c.ap, sizeof(u8*)*(size_t)c.n);
      g->nCarry += c.n;
      c.n = 0;
      pBf->nDiscardCarry += c.nOp;
    }
  }
  for(i=0; i<c.n; i++) sqlite3_free(c.ap[i]);
  sqlite3_free(c.ap);
  sqlite3_free(c.aCur);
  *pRc = rc;
  return bAny && rc==SQLITE_OK;
#else
  UNUSED_PARAMETER(pBf); UNUSED_PARAMETER(p);
  *pRc = SQLITE_OK;
  return 0;
#endif
}

/*
** ROLLBACK TO a savepoint inside the transaction (2026-12-22): the log frames
** it discarded may have carried deferred commits of earlier transactions.  Their
** content is still in base pages, but uncommitted ones -- so if the transaction
** itself rolls back later, the carry is the only copy.
*/
int sqlite3BfBtreeSavepointCarry(Btree *p){
  BfCache *pBf = 0;
  int rc = SQLITE_OK;
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 || sqlite3PagerBfPruneClean(p->pBt->pPager) ) return SQLITE_OK;
  (void)bfCarryDiscarded(pBf, p, &rc);
  if( rc==SQLITE_OK ) sqlite3PagerBfPrune(p->pBt->pPager);
  return rc;
}

#ifdef SQLITE_BF_AUDIT
/*
** Debug-only invariant audit (SQLITE_BF_AUDIT, 2026-10-24).
**
** The differential oracles see a cache bug only when a wrong answer reaches a
** SELECT, often many statements after the state went wrong (2026-10-24: the
** deferred-commit ROLLBACK bug needed a 2,800-line script delta-reduced to 9
** statements).  Like bbtree's check_invariants after every fuzzed operation,
** this checks the record cache against the log at the moment state changes:
** after every commit, rollback and cache rebuild/catch-up.  It aborts at the
** first violation, naming the key and the event.
**
** The rule: every record the cache holds for a key agrees with the key's
** committed state.  That state comes from this connection's committed-but-
** unlogged deferred commits first (group carry + open batch, newest), else
** from the WAL op index at the snapshot.  Violations:
**   stranded   a DIRTY record under a leaf that does not own its key now.
**              Clean stranded copies (BFOP_CACHE/PHANTOM) are counted, not
**              fatal: balance_quick leaves the records a merge just wrote out
**              as clean copies under the old leaf (e.g. rows 336..338 under
**              leaf 7 after leaf 11 was appended for keys > 335).  They are
**              never served -- lookups descend to the owner leaf, and the old
**              leaf's range only grows back through balance_nonroot, which
**              forgets its records -- so single-connection they cost ring
**              space, not answers.  (Dirty stranded records lost committed
**              data on the BEGIN CONCURRENT branch: c730ee662.)
**   stale      a dirty op for a key the log says is merged into pages
**   no-log     a committed dirty record neither logged nor held in memory
**   mismatch   live row vs DELETE, tombstone vs INSERT, or a different value
** Full-page copies are checked for cells of keys whose state is DELETE.
** Not a release feature: it walks the whole cache at every commit.
*/
typedef struct BfAuditCtx BfAuditCtx;
struct BfAuditCtx {
  BfWalIndex *pIdx;       /* the WAL op index */
  BfWalIndex *pMem;       /* carry + open batch, or 0 */
  u32 mx;                 /* snapshot */
  void *pBt;
  const char *zWhen;
  int nBad;
  int nCleanStranded;     /* counted, not fatal (see above) */
};
static int bfAuditState(BfAuditCtx *c, u32 root, const u8 *k, BfKeyState *st,
                        int *pbMem){
  *pbMem = 0;
  if( c->pMem && sqlite3BfWalIndexKeyState(c->pMem, root, k, 0xffffffffu, 1, st)
   && st->op>=0 ){
    *pbMem = 1;
    return 1;
  }
  return sqlite3BfWalIndexKeyState(c->pIdx, root, k, c->mx, 0, st);
}
static void bfAuditReport(BfAuditCtx *c, u32 pgno, u32 root, const u8 *k, int op,
                          const char *zWhy){
  fprintf(stderr, "BF-AUDIT (%s): leaf %u root %u key %lld op %d: %s (mx %u)\n",
          c->zWhen, pgno, root, (long long)bfDecodeRowid(k), op, zWhy, c->mx);
  c->nBad++;
}
static int bfAuditCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfAuditCtx *c = (BfAuditCtx*)pCtx;
  BfMiniPage *pMini;
  int i, n;
  if( pgno<=1 ) return 0;
  if( pEntry->pFull && !pEntry->bFullStale ){
    BfMiniPage *pF = (BfMiniPage*)pEntry->pFull;
    const u8 *a = (const u8*)BF_FULL_PAGE_DATA(pF);
    if( a[0]==0x0d && pF->rootPgno>1 ){
      int nCell = (a[3]<<8)|a[4], k, bMem;
      for(k=0; k<nCell; k++){
        int off = (a[8+2*k]<<8)|a[9+2*k];
        u64 nPay, rid;
        u8 key[8];
        u8 opM = 0;
        BfKeyState st;
        off += sqlite3GetVarint(&a[off], &nPay);
        sqlite3GetVarint(&a[off], &rid);
        bfEncodeRowid((i64)rid, key);
        if( bfAuditState(c, pF->rootPgno, key, &st, &bMem) && st.op==BFWAL_OP_DELETE
         && !(pEntry->locType==BF_LOC_MINI && pEntry->pPage   /* M2a: beside it */
              && sqlite3BfMiniPageLookupOp((BfMiniPage*)pEntry->pPage, key, 8, &opM)
              && opM==BFOP_DELETE) ){
          bfAuditReport(c, pgno, pF->rootPgno, key, -1,
                        "full-page cell present, state says DELETE");
        }
      }
    }
  }
  if( pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( pMini->rootPgno<=1 ) return 0;
  n = sqlite3BfMiniPageCount(pMini);
  for(i=0; i<n; i++){
    const u8 *pK, *pV; int nK, nV; u8 op;
    BfKeyState st;
    int bMem, bHave, bUnlogged;
    if( !sqlite3BfMiniPageAt(pMini, i, &pK, &nK, &pV, &nV, &op) || nK!=8 ) continue;
    bUnlogged = sqlite3BfMiniPageDirtyUnloggedAt(pMini, i, 0, 0, 0, 0, 0);
    {
      int rcOwn = SQLITE_OK;   /* audit: a failed descent just skips the check */
      u32 own = sqlite3BfLeafForKey(c->pBt, pMini->rootPgno, pK, &rcOwn);
      if( own!=0 && own!=pgno ){
        if( op==BFOP_INSERT || op==BFOP_DELETE ){
          bfAuditReport(c, pgno, pMini->rootPgno, pK, op, "dirty record stranded "
                        "under a leaf that does not own the key");
        }else{
          c->nCleanStranded++;
        }
        continue;
      }
    }
    bHave = bfAuditState(c, pMini->rootPgno, pK, &st, &bMem);
    if( bUnlogged && !bMem ){
      bfAuditReport(c, pgno, pMini->rootPgno, pK, op,
                    "committed dirty record in no log (not logged, not carried)");
      continue;
    }
    if( !bHave ) continue;              /* no op for the key: pages hold it */
    if( st.op<0 ){
      if( op==BFOP_INSERT || op==BFOP_DELETE ){
        bfAuditReport(c, pgno, pMini->rootPgno, pK, op,
                      "buffered op on a key the log says is merged");
      }
      continue;
    }
    if( st.op==BFWAL_OP_DELETE && (op==BFOP_INSERT || op==BFOP_CACHE) ){
      bfAuditReport(c, pgno, pMini->rootPgno, pK, op, "live row, state says DELETE");
    }else if( st.op==BFWAL_OP_INSERT && op==BFOP_DELETE ){
      bfAuditReport(c, pgno, pMini->rootPgno, pK, op, "tombstone, state says INSERT");
    }else if( st.op==BFWAL_OP_INSERT && (op==BFOP_INSERT || op==BFOP_CACHE)
           && ((u32)nV!=st.nVal || (nV>0 && memcmp(pV, st.pVal, nV)!=0)) ){
      bfAuditReport(c, pgno, pMini->rootPgno, pK, op, "value differs from the state");
    }
  }
  return 0;
}
/* The carry and the open batch as one index (newest per key wins). */
static BfWalIndex *bfAuditMemIndex(BfCache *pBf){
  BfGroup *g = (BfGroup*)pBf->pGroupCommit;
  BfWalIndex *pMem;
  int i;
  if( g==0 || (g->nCarry==0 && g->nOpen==0) ) return 0;
  pMem = sqlite3BfWalIndexNew();
  if( pMem==0 ) return 0;
  for(i=0; i<g->nCarry; i++){
    sqlite3BfWalIndexAddFrame(pMem, g->apCarry[i], g->szPage, 0xfffffffeu);
  }
  if( g->nOpen>0 ){
    u8 *aCopy = (u8*)sqlite3_malloc(g->szPage);
    if( aCopy ){
      BfWalBatch b = g->batch;
      memcpy(aCopy, g->aBuf, g->szPage);
      b.aBuf = aCopy;
      sqlite3BfWalBatchFinish(&b);
      sqlite3BfWalIndexAddFrame(pMem, aCopy, g->szPage, 0xffffffffu);
      sqlite3_free(aCopy);
    }
  }
  return pMem;
}
void sqlite3BfAudit(Btree *p, const char *zWhen){
  BfCache *pBf = 0;
  BfAuditCtx c;
  u32 aSnap[3] = {0,0,0};
  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 ) return;
  memset(&c, 0, sizeof(c));
  c.pIdx = sqlite3PagerBfWalIndex(p->pBt->pPager);
  if( c.pIdx==0 || !sqlite3PagerBfSnapshot(p->pBt->pPager, aSnap) ) return;
  c.mx = aSnap[0];
  c.zWhen = zWhen;
  c.pBt = p->pBt;
  c.pMem = bfAuditMemIndex(pBf);
  sqlite3BfMapIterate(pBf, bfAuditCallback, &c);
  sqlite3BfWalIndexFree(c.pMem);
  pBf->nAuditCleanStranded += (u64)c.nCleanStranded;
  if( c.nBad ){
    fprintf(stderr, "BF-AUDIT (%s): %d violation(s)\n", zWhen, c.nBad);
    abort();
  }
}
#endif /* SQLITE_BF_AUDIT */

static int bfRehydrateFromLog(Btree *p, u8 **apStage, int nStage){
  BfCache *pBf = 0;
  BfGroup *g;
  BfWalIndex *pTmp = 0;
  int rc = SQLITE_OK;
  int i;

  if( p && p->pBt ) pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf ){
    int bAllDurable = 0;
    int bCarried;
    u64 nDropBefore;
    sqlite3BfBtreeClearCache(p);
    pBf->nFlushed = 0;       /* every flush of this txn was rolled back too */
    pBf->bFlushedOom = 0;
    /* Size the ring for the replay (2026-10-12).  The cache is empty now, so it
    ** can be rebuilt at any capacity: grow it when the committed dirty set will
    ** not fit (replay cannot evict dirty records and used to DROP them), and
    ** come back to the configured size once a later rebuild fits in it. */
    {
      u64 need = sqlite3PagerBfReplayBound(p->pBt->pPager, pBf);
      u64 want = sqlite3BfCacheBufferSize();
      u64 cap = want;
      while( cap < need + need/4 + 65536 ) cap <<= 1;   /* power of two */
      /* Rebuilding frees the ring's memory, where the plain clear above only
      ** unlinked mappings and left the slabs in place.  An open cursor may
      ** still hold a raw mini-page pointer (merge scans), so resize only when
      ** none is open: always true for a snapshot rebuild (no transaction). */
      if( cap!=pBf->cb.capacity && p->pBt->pCursor==0 ){
        sqlite3BfCircularBufferDestroy(&pBf->cb);
        rc = sqlite3BfCircularBufferInit(&pBf->cb, cap);
        pBf->nDirty = 0;
        if( rc!=SQLITE_OK ) return rc;
        if( cap>want ) pBf->nRingGrow++;
      }else if( p->pBt->pCursor==0 ){
        /* Same size: every block was just unlinked -- make it free space. */
        sqlite3BfCircularBufferReset(&pBf->cb);
        pBf->nDirty = 0;
      }
      if( cap>pBf->nRingPeak ) pBf->nRingPeak = cap;
    }
    nDropBefore = pBf->nReplayDropped;
    bCarried = bfCarryDiscarded(pBf, p, &rc);
    if( rc==SQLITE_OK ){
      rc = sqlite3PagerBfReplayLog(p->pBt->pPager, pBf, &bAllDurable,
                                   bfLeafForKeyCb, p->pBt);
    }
    if( bCarried ) bAllDurable = 1;    /* the discarded ops are carried now */
    g = (BfGroup*)pBf->pGroupCommit;
    if( rc==SQLITE_OK && g==0 && nStage>0 ){
      g = bfGroupGet(pBf, pBf->szPage);
      if( g==0 ) rc = SQLITE_NOMEM_BKPT;
    }
    if( rc==SQLITE_OK && g ){
      /* Everything committed that lives only in memory joins the carry, in log
      ** order: what was already carried, then this transaction's stage, then
      ** the open batch.  The carry is kept, not consumed: a later rollback
      ** needs it again, and the next staging point writes it. */
      for(i=0; rc==SQLITE_OK && i<nStage; i++){
        rc = bfGroupCarryAdd(g, apStage[i]);
        apStage[i] = 0;
      }
      if( rc==SQLITE_OK && g->nOpen>0 ){
        u8 *aCopy = (u8*)sqlite3_malloc(g->szPage);
        if( aCopy==0 ){
          rc = SQLITE_NOMEM_BKPT;
        }else{
          BfWalBatch b = g->batch;
          memcpy(aCopy, g->aBuf, g->szPage);
          b.aBuf = aCopy;
          sqlite3BfWalBatchFinish(&b);
          rc = bfGroupCarryAdd(g, aCopy);
          /* nTxn is kept: these are still deferred commits, and the window
          ** (N-1 acknowledged commits at most) counts them. */
          g->nOpen = 0;
          sqlite3BfWalBatchInit(&g->batch, g->aBuf, g->szPage);
        }
      }
      if( rc==SQLITE_OK && g->nCarry>0 ){
        pTmp = sqlite3BfWalIndexNew();
        if( pTmp==0 ) rc = SQLITE_NOMEM_BKPT;
        for(i=0; rc==SQLITE_OK && i<g->nCarry; i++){
          if( sqlite3BfWalIndexAddFrame(pTmp, g->apCarry[i], g->szPage,
                                        0xffffffffu)!=BFWAL_OK ){
            rc = SQLITE_CORRUPT_BKPT;
          }
        }
        if( rc==SQLITE_OK ){
          rc = sqlite3BfCacheReplayWal(pBf, pTmp, 0xffffffffu, 1,
                                       bfLeafForKeyCb, p->pBt);
        }
      }
    }
    /* Every record now in the cache is in the WAL or in the carry, both of
    ** which will be written without the cache's help -- unless the rollback
    ** discarded WAL frames that carried some ops (then they exist only in the
    ** cache and must be logged again by the next commit). */
    if( rc==SQLITE_OK && bAllDurable ){
      sqlite3BfMapIterate(pBf, bfMarkLoggedCallback, NULL);
      sqlite3BfUnlogListReset(pBf);
    }
    /* A dropped replay is a lost committed record: fail rather than answer
    ** from a cache that is missing rows. */
    if( rc==SQLITE_OK && pBf->nReplayDropped!=nDropBefore ){
      sqlite3_log(SQLITE_FULL, "BF replay could not hold %llu committed records",
                  (unsigned long long)(pBf->nReplayDropped - nDropBefore));
      rc = SQLITE_FULL;
    }
  }
  sqlite3BfWalIndexFree(pTmp);
  for(i=0; i<nStage; i++) sqlite3_free(apStage[i]);
  sqlite3_free(apStage);
#ifdef SQLITE_BF_AUDIT
  if( rc==SQLITE_OK ) sqlite3BfAudit(p, "rehydrate");
#endif
  return rc;
}
#endif /* SQLITE_BF_INSERT_BUFFERING */

/* -------------------------------------------------------------------------
** Public btree hooks
** ----------------------------------------------------------------------- */

/*
** Fetch payload for a point read from the BF mini-page cache.
**
** Mini-pages are keyed by pgnoRoot so this works whether the cursor is
** at the root (after BF short-circuited a moveto) or at a leaf page.
*/
int sqlite3BfBtreeFetchPayload(
  BtCursor *pCur,
  u32 offset,
  u32 amt,
  void *pBuf
){
  BtShared *pBt;
  BfCache  *pBf;
  i64  rowid;
  int  nBuf, nReq;
  void *pOut = pBuf;
  void *pTmp = 0;
  int  rc;

  if( !pCur || !pCur->pBt ) return SQLITE_NOTFOUND;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return SQLITE_NOTFOUND;
  if( amt==0 ) return SQLITE_OK;
  if( !pCur->curIntKey ) return SQLITE_NOTFOUND;  /* index tables: unsupported */

  /* Key by the leaf the cursor sits on; refuse (read from base) otherwise. */
  u32 leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return SQLITE_NOTFOUND;

  rowid = pCur->info.nKey;

  {
    u64 nReq64 = (u64)offset + (u64)amt;
    if( nReq64>(u64)0x7fffffff ) return SQLITE_NOTFOUND;
    nReq = (int)nReq64;
  }

  if( offset>0 ){
    pTmp = sqlite3_malloc64((u64)nReq);
    if( !pTmp ){
      BF_BT_TRACE("payload-alloc-failed", NULL, nReq);
      return SQLITE_NOMEM_BKPT;
    }
    pOut = pTmp;
  }
  nBuf = nReq;

  {
    u8 keyBuf[8];
    bfEncodeRowid(rowid, keyBuf);
    rc = sqlite3BfRecordRead(pBf, leaf, keyBuf, 8, pOut, &nBuf);
  }

  if( rc==BF_OK ){
    if( offset>0 ){
      if( nBuf<nReq ){
        sqlite3_free(pTmp);
        pBf->nMiniPageMiss++;
        return SQLITE_NOTFOUND;
      }
      memcpy(pBuf, &((u8*)pOut)[offset], amt);
      sqlite3_free(pTmp);
    }
    pBf->nMiniPageHit++;
    return SQLITE_OK;
  }

  if( pTmp ) sqlite3_free(pTmp);
  pBf->nMiniPageMiss++;
  return SQLITE_NOTFOUND;
}

/*
** Buffer a cell insert into the BF mini-page.
** Called when BF write-buffering wants to skip the base page entirely.
** Only used for rowid tables with small payloads.
*/
/*
** Can a DIRTY record of nVal value bytes be committed at all?  Commit logs it
** as ONE record inside ONE WAL frame, whose payload is a page (bf_wal.h); a
** record that does not fit an empty batch fails the whole commit with
** SQLITE_CORRUPT (bfLogRecord).  BF_MAX_MINI_PAGE is 4096, so with 4 KiB pages
** the mini-page limit always bound first and this could not happen -- at 512
** or 1024 B pages an INSERT of a ~1.8 KB row failed as "malformed" (found
** 2026-09-30 by gen_blind_stress.py, which now runs small pages).  Every path
** that creates a dirty record asks this first and writes through otherwise.
*/
static int bfDirtyRecordFits(BfCache *pBf, int nVal){
  BfWalRec r;
  memset(&r, 0, sizeof(r));
  r.pgno = 2; r.rootPgno = 2; r.op = BFWAL_OP_INSERT; r.nKey = 8; r.nVal = nVal;
  /* M5: and it must fit a mini-page at its cap (BF_MAX_MINI_GROW) -- the
  ** reference's cb_max_record_size plays this role -- or the buffered write
  ** would have nowhere to live and would fall back after building a page. */
  if( (u64)sizeof(BfMiniPage) + sizeof(BfKVMeta) + 8 + (u64)nVal
        > (u64)BF_MAX_MINI_GROW ){
    return 0;
  }
  return sqlite3BfWalRecSize(&r) <= pBf->szPage - BFWAL_HDRSIZE;
}

int sqlite3BfBtreeInsertCell(
  BtCursor *pCur,
  const void *pKey,
  int nKey,
  const void *pData,
  int nData
){
  BtShared *pBt;
  BfCache  *pBf;
  int rc;

  if( !pCur || !pCur->pBt ) return SQLITE_NOTFOUND;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return SQLITE_NOTFOUND;

  if( nData>BF_MAX_MINI_PAGE || nKey!=8 || !bfDirtyRecordFits(pBf, nData) ){
    pBf->nInsertRefused++;
    return SQLITE_FULL;
  }

  /* Per-leaf keying (Phase 1): buffer the insert into the mini-page of the
  ** leaf the cursor has descended to, not the table root.  If the cursor is
  ** not parked on a real leaf, refuse so the caller does a base write. */
  {
    u32 leaf = bfCursorLeafPgno(pCur);
    if( leaf==0 ){ pBf->nInsertRefused++; return SQLITE_FULL; }
    rc = sqlite3BfRecordWrite(pBf, leaf, pKey, nKey, pData, nData, BFOP_INSERT);
    if( rc==BF_OK ){
      bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
      pBf->bDirtyInserts = 1;  /* arm the pre-mutation/pre-scan flush */
      pBf->nBufferedInserts++;
      return SQLITE_OK;
    }
  }
  if( rc==SQLITE_NOMEM ) return SQLITE_NOMEM;
  pBf->nInsertRefused++;

  /* The mini-page is full and could not be upgraded (at max size class), or
  ** the circular buffer is out of memory.  We must NOT evict this table's
  ** dirty mini-page to make room: that would discard the buffered inserts
  ** already accumulated for this transaction (eviction marks records clean
  ** without applying them).  Instead, fall through to the normal base-page
  ** write for this record.  The records already buffered stay dirty and are
  ** applied to the base table by the commit-time flush. */
  return SQLITE_FULL;  /* caller falls through to base-page write */
}

/*
** Invalidate the per-leaf read cache for a row being deleted, by writing a
** negative-cache entry on the leaf the delete descended to.  The base-page
** delete still happens after this (deletes are write-through in Phase 0/1), so
** the entry is a CLEAN BFOP_PHANTOM, not a dirty tombstone: it only suppresses
** a stale BFOP_CACHE for this rowid on the same leaf and never needs flushing.
** (Write-back deletes — dirty leaf tombstones — return in Phase 2.)
*/
int sqlite3BfBtreeDeleteCell(
  BtCursor *pCur,
  const void *pKey,
  int nKey
){
  BtShared *pBt;
  BfCache  *pBf;
  u8        keyBuf[8];
  u32       leaf;

  /* Best-effort cache invalidation: "no BF cache to touch" is success, not an
  ** error.  sqlite3BtreeDelete propagates any rc other than OK/FULL, so the
  ** sibling hooks (CacheRecord/Promote/Phantom) all return OK here too;
  ** returning SQLITE_NOTFOUND would abort the base delete whenever BF is
  ** unavailable — globally off (PRAGMA bf_cache=OFF), during a bypass flush
  ** replay, or disabled for an auto-vacuum DB (btreeUsesBfCache). */
  if( !pCur || !pCur->pBt ) return SQLITE_OK;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return SQLITE_OK;

  /* Key by the leaf holding the row.  If the cursor is not on a leaf there is
  ** no cache entry to invalidate here; the base delete is authoritative. */
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return SQLITE_OK;

  /* Canonicalise rowid keys to the same 8-byte big-endian encoding used by
  ** the read paths.  The caller passes the raw i64 bytes (native endianness);
  ** without this, the entry would be stored under a key the big-endian lookups
  ** can never match, leaving a stale cached row visible. */
  if( nKey==(int)sizeof(i64) ){
    i64 rowid;
    memcpy(&rowid, pKey, sizeof(i64));
    bfEncodeRowid(rowid, keyBuf);
    pKey = keyBuf;
    nKey = 8;
  }

  /* A PHANTOM is an in-place same-or-smaller overwrite of any existing cache
  ** record for this key, so it cannot fail for space; ignore the result. */
  (void)sqlite3BfRecordWrite(pBf, leaf, pKey, nKey, "", 0, BFOP_PHANTOM);
  bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
  return SQLITE_OK;
}

#if defined(SQLITE_BF_INSERT_BUFFERING) && !defined(SQLITE_BF_NO_WRITEBACK_DELETE)
/*
** Stage 2.3 — write-back delete.  Buffer a dirty BFOP_DELETE tombstone for the
** rowid `pKey` (raw i64 bytes) on the leaf the delete cursor is positioned on,
** leaving the base cell in place to be removed lazily at flush/commit.  The
** tombstone is honoured by point reads (moveto_table_finish, bf_status==2),
** the descent shortcut (BF_DELETED ⇒ no shortcut ⇒ full descent reports absent)
** and forward merge scans (bfMergePick suppresses the matching base cell); the
** flush replay applies it through bfApplyOneRecord (moveto+delete, with
** "key not found in base" treated as success — the row may have existed only as
** a buffered insert the tombstone cancels in-place inside the mini-page).
**
** Returns SQLITE_OK if buffered (caller skips the base delete), SQLITE_FULL if
** the mini-page is full at its max size class (caller falls through to a base
** delete), or SQLITE_NOMEM.
*/
int sqlite3BfBtreeBufferDelete(BtCursor *pCur, const void *pKey, int nKey){
  BtShared *pBt;
  BfCache  *pBf;
  u8        keyBuf[8];
  u32       leaf;
  int       rc;

  if( !pCur || !pCur->pBt ) return SQLITE_FULL;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return SQLITE_FULL;

  /* Key by the leaf the delete descended to; if the cursor is not on a real
  ** leaf there is nowhere to home the tombstone — refuse, base delete proceeds. */
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return SQLITE_FULL;

  /* Canonical 8-byte big-endian rowid key (same encoding as the read paths). */
  if( nKey==(int)sizeof(i64) ){
    i64 rowid;
    memcpy(&rowid, pKey, sizeof(i64));
    bfEncodeRowid(rowid, keyBuf);
    pKey = keyBuf;
    nKey = 8;
  }

  rc = sqlite3BfRecordWrite(pBf, leaf, pKey, nKey, "", 0, BFOP_DELETE);
  if( rc==BF_OK ){
    bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
    pBf->bDirtyInserts = 1;   /* arm the pre-mutation/pre-scan flush */
    pBf->nWriteBackDeletes++;
    return SQLITE_OK;
  }
  if( rc==SQLITE_NOMEM ) return SQLITE_NOMEM;
  return SQLITE_FULL;        /* mini-page full: caller does a base delete */
}

/*
** Stage 2.3 — forward merge-scan tombstone test.  Returns 1 iff rowid `rowid`
** has a dirty BFOP_DELETE tombstone on leaf `leaf`'s mini-page, so the merge
** scan must suppress the matching base cell.  A clean BFOP_PHANTOM (key the
** base never held) does NOT suppress; only a write-back delete does.
*/
int sqlite3BfBtreeKeyTombstoned(BtCursor *pCur, Pgno leaf, i64 rowid){
  BtShared   *pBt;
  BfCache    *pBf;
  BfMapEntry *pEntry;
  BfMiniPage *pMini;
  u8          keyBuf[8], op = 0;

  if( !pCur || !pCur->pBt || leaf<=1 ) return 0;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return 0;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( !pEntry || pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  bfEncodeRowid(rowid, keyBuf);
  if( !sqlite3BfMiniPageLookupOp(pMini, keyBuf, 8, &op) ) return 0;
  return op==BFOP_DELETE;
}
#endif /* SQLITE_BF_INSERT_BUFFERING && !SQLITE_BF_NO_WRITEBACK_DELETE */

#if defined(SQLITE_BF_INSERT_BUFFERING)
/*
** D3-core (2026-09-29).  A buffered BFOP_INSERT may SHADOW a base cell of the
** same key: an UPDATE buffered by D3a, a recovery replay of one, or a
** re-insert after a write-back delete.  The dirty record is the newer value and
** wins, as in the reference, whose insert is an upsert (mini_page_op.rs:474).
** The merge scans already honour that (bfMergePick: insKey==baseKey); the point
** seek's exact-match exit asks this function, and parks on the mini-page record
** when the answer is BFOP_INSERT.
**
** Since 2026-10-13 the same probe also answers the tombstone question
** (BFOP_DELETE: report the row absent), which the exact-match exit used to ask
** sqlite3BfBtreeKeyTombstoned separately -- two searches of one mini-page, ~10%
** of a buffered-UPDATE commit's cycles.  Returns BFOP_INSERT, BFOP_DELETE or
** -1.  Gated on the mini-page's O(1) dirty flag only, not bDirtyInserts:
** KeyTombstoned never consulted that one, and a tombstone must not be missed.
*/
int sqlite3BfBtreeKeyDirtyOpAny(BtCursor *pCur, Pgno leaf, i64 rowid){
  BfCache    *pBf;
  BfMapEntry *pEntry;
  u8          keyBuf[8], op = 0;

  if( !pCur || !pCur->pBt || leaf<=1 ) return -1;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return -1;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( !pEntry || pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ) return -1;
  if( !sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage) ) return -1;
  bfEncodeRowid(rowid, keyBuf);
  if( !sqlite3BfMiniPageLookupOp((BfMiniPage*)pEntry->pPage, keyBuf, 8, &op) ){
    return -1;
  }
  return (op==BFOP_INSERT || op==BFOP_DELETE) ? (int)op : -1;
}

/*
** D3b (2026-09-29) -- blind insert.
**
** The known-leaf bitmap.  NoteLeaf runs when a descent has just entered a
** table leaf through its parent (moveToChild), i.e. a NON-root leaf: a root
** changes from leaf to interior in place (balance_deeper) without being freed,
** so roots are never recorded -- and a root is never reached as a child anyway.
** Every other page keeps its level until freePage2 frees it; allocation and
** rollback clear the bit too (bf_cache.h, BfCache.aLeafBit).
*/
void sqlite3BfBtreeNoteLeaf(BtCursor *pCur){
  BfCache *pBf;
  if( pCur->iPage<1 || !pCur->pPage->leaf || !pCur->pPage->intKey ) return;
  pBf = sqlite3PagerGetBfCache(pCur->pBt->pPager);
  if( pBf ) sqlite3BfLeafBitSet(pBf, pCur->pPage->pgno);
}
void sqlite3BfBtreeNoteBlindMiss(BtCursor *pCur){
  BfCache *pBf = btreeGetBfCache(pCur->pBt);
  if( pBf ) pBf->nBlindNoLeaf++;
}
void sqlite3BfBtreeNotePageAllocated(BtShared *pBt, Pgno pgno){
  BfCache *pBf = pBt ? sqlite3PagerGetBfCache(pBt->pPager) : 0;
  if( pBf ) sqlite3BfLeafBitClear(pBf, pgno);
}

/*
** The blind descent's test at the leaf edge: may the upsert buffer against
** chldPg without reading it?  Only if it is a known leaf.  Counts the misses.
*/
int sqlite3BfBtreeBlindChild(BtCursor *pCur, Pgno chldPg){
  BfCache *pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return 0;
  /* Not counted here: this runs at EVERY level of the descent, so a miss here
  ** at an interior level is not a declined blind insert.  sqlite3BtreeInsert
  ** counts one per insert that reached no known leaf (sqlite3BfBtreeNoteBlindMiss). */
  return chldPg>1 && sqlite3BfLeafBitTest(pBf, chldPg);
}

/*
** Buffer the upsert of `rowid` on the leaf the blind descent stopped above
** (pCur->bfLeaf, BTCF_BfLeaf).  Whether the key exists does not matter: a
** BFOP_INSERT over a base cell shadows it (D3-core), over a buffered record it
** replaces it, over a tombstone or a phantom it revives the row.  It must
** still note the rowid for OP_NewRowid, as a buffered insert does.
** SQLITE_OK, SQLITE_FULL (caller seeks for real and writes as usual), NOMEM.
*/
int sqlite3BfBtreeBlindInsert(BtCursor *pCur, i64 rowid,
                              const void *pData, int nData){
  BfCache *pBf;
  u8 keyBuf[8];
  u32 leaf;
  int rc;

  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return SQLITE_FULL;
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 || nData>BF_MAX_MINI_PAGE || !bfDirtyRecordFits(pBf, nData) ){
    pBf->nBlindRefused++;
    return SQLITE_FULL;
  }
  bfEncodeRowid(rowid, keyBuf);
  rc = sqlite3BfRecordWrite(pBf, leaf, keyBuf, 8, pData, nData, BFOP_INSERT);
  if( rc==BF_OK ){
    bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
    pBf->bDirtyInserts = 1;
    pBf->nBlindInserts++;
    return SQLITE_OK;
  }
  if( rc==SQLITE_NOMEM ) return SQLITE_NOMEM;
  pBf->nBlindRefused++;
  return SQLITE_FULL;
}

void sqlite3BfBtreeNoteShadowServe(BtCursor *pCur){
  BfCache *pBf = (pCur && pCur->pBt) ? btreeGetBfCache(pCur->pBt) : 0;
  if( pBf ) pBf->nShadowServes++;
}

/*
** D3a (2026-09-29): buffer an existing-row overwrite.  The cursor is on the row
** (a base cell, a BF-served leaf, or a mini-page record); the new value becomes
** a BFOP_INSERT on that leaf -- an in-place upsert when the leaf already holds
** the key, a shadow of the base cell otherwise -- and no base page is written.
** It is logged, replayed, flushed and checkpointed exactly like a buffered
** insert: every consumer of BFOP_INSERT already treats it as an upsert
** (bfApplyOneRecord's sqlite3BtreeInsert overwrites; replay rebuilds the
** record).  SQLITE_FULL: the caller writes the base cell as before.
*/
int sqlite3BfBtreeUpdateCell(BtCursor *pCur, i64 rowid,
                             const void *pData, int nData){
  BfCache *pBf;
  u8 keyBuf[8];
  u32 leaf;
  int rc;

  if( !pCur || !pCur->pBt ) return SQLITE_FULL;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return SQLITE_FULL;
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 || nData>BF_MAX_MINI_PAGE || !bfDirtyRecordFits(pBf, nData) ){
    pBf->nUpdateFallbacks++;
    return SQLITE_FULL;
  }
  bfEncodeRowid(rowid, keyBuf);
  rc = sqlite3BfRecordWrite(pBf, leaf, keyBuf, 8, pData, nData, BFOP_INSERT);
  if( rc==BF_OK ){
    bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
    pBf->bDirtyInserts = 1;
    pBf->nBufferedUpdates++;
    return SQLITE_OK;
  }
  if( rc==SQLITE_NOMEM ) return SQLITE_NOMEM;
  pBf->nUpdateFallbacks++;
  return SQLITE_FULL;
}
#endif /* SQLITE_BF_INSERT_BUFFERING */

/*
** Stage 2.1 — scan-mode gate.  Decide whether the upcoming scan on pCur may
** use merge-iteration (Stage 2.2), in which case the wholesale pre-scan flush
** is skipped and btreeNext/Previous merge each leaf's mini-page with its base
** cells on the fly, honouring buffered inserts and tombstones.  When merge-
** iteration is NOT available the scan must fall back to the Phase 1 behaviour:
** flush every dirty mini-page of the table up front so a plain base-tree walk
** sees all rows.
**
** Stage 2.2 (forward INSERT-injection merge) is compiled only with
** SQLITE_BF_INSERT_BUFFERING — it is the only configuration in which dirty
** records (buffered BFOP_INSERT) exist at all.  In every other build there is
** nothing to merge, so the gate returns 0 and the scan flushes (a no-op when
** nothing is buffered), preserving Phase 1 behaviour byte-for-byte.
**
** When eligible, merge mode requires: an intkey (rowid) table cursor on a real
** table (pgnoRoot>1), a non-write cursor (write cursors get saved/restored from
** unsafe points, so they keep the pre-flush), and at least one buffered insert
** outstanding (pBf->bDirtyInserts).  Reverse iteration, COUNT and LAST keep the
** pre-flush (see their call sites); only forward Next/First merge.
*/
#if defined(SQLITE_BF_INSERT_BUFFERING)
static int bfScanCanMerge(BtCursor *pCur){
  BfCache *pBf;
  if( !pCur || !pCur->pBt ) return 0;
  /* curIntKey is only latched by moveToRoot (btree.c), so it is still 0 on a
  ** cursor that has not descended yet — which is exactly the state
  ** sqlite3BtreeFirst arms merge in.  pKeyInfo==0 is the static "this is a
  ** rowid table cursor" fact, known from cursor creation, so use it as the
  ** pre-descent form of the same test (without it merge never armed on a fresh
  ** cursor and every scan fell back to the flush path). */
  /* CORRECTION 2026-09-30: curIntKey is not 0 before the first descent, it is
  ** UNINITIALISED -- it lives past BTCURSOR_FIRST_UNINIT, and btreeCursor never
  ** sets it (0xAA under SQLITE_DEBUG).  The old test, (!curIntKey && pKeyInfo),
  ** therefore let garbage arm a merge scan on an INDEX cursor, and the next
  ** step reported SQLITE_CORRUPT from bfMergePick's leaf check: a covering-
  ** index count(*) inside a transaction with buffered rows, whenever the
  ** cursor's memory happened to hold a non-zero byte.  pKeyInfo alone is the
  ** static fact: rowid table iff pKeyInfo==0. */
  if( pCur->pKeyInfo!=0 || pCur->pgnoRoot<=1 ) return 0;
  if( (pCur->curFlags & BTCF_WriteFlag)!=0 ) return 0;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf || !pBf->bDirtyInserts ) return 0;
  return 1;
}
#endif

/*
** Begin a forward merge scan (Stage 2.2).  Called only from sqlite3BtreeFirst
** (full-table forward scans).  If the cursor is eligible — buffering build,
** intkey table, non-write cursor, and buffered inserts outstanding — arm merge
** mode on the cursor and return 1; the caller then SKIPS the pre-scan flush and
** lets btreeNext merge each leaf's buffered inserts with its base cells.  When
** ineligible returns 0 and the caller flushes as in Phase 1.
**
** Range seeks (TableMovetoForScan), LAST and COUNT keep the pre-scan flush:
** they position via TableMoveto, which has no merge awareness, so they must see
** materialised rows.  Only First/Next merge.
*/
int sqlite3BfBtreeBeginMergeScan(BtCursor *pCur){
#if defined(SQLITE_BF_INSERT_BUFFERING) && !defined(SQLITE_BF_NO_MERGE_SCAN)
  BfCache *pBf;
  if( !bfScanCanMerge(pCur) ) return 0;
  pCur->bfMerge = 1;
  pCur->bfMergeRev = 0;
  pCur->bfOnMini = 0;
  pCur->bfBaseDone = 0;
  pCur->bfMergeLeaf = 0; pCur->bfIxBoundLeaf = 0;
  pCur->bfIx = 0;
  pBf = btreeGetBfCache(pCur->pBt);
  if( pBf ) pBf->nMergeScans++;
  return 1;
#else
  (void)pCur;
  return 0;
#endif
}

/*
** Begin a REVERSE merge scan (Stage 2.4).  Called only from sqlite3BtreeLast
** (full-table backward scans).  Same eligibility test as the forward arm; the
** cursor is additionally marked bfMergeRev so btreePrevious steps through
** bfMergePickPrev and a stray forward step bails instead of mis-merging.
*/
int sqlite3BfBtreeBeginMergeScanRev(BtCursor *pCur){
#if defined(SQLITE_BF_INSERT_BUFFERING) && !defined(SQLITE_BF_NO_MERGE_SCAN)
  BfCache *pBf;
  if( !bfScanCanMerge(pCur) ) return 0;
  pCur->bfMerge = 1;
  pCur->bfMergeRev = 1;
  pCur->bfOnMini = 0;
  pCur->bfBaseDone = 0;
  pCur->bfMergeLeaf = 0; pCur->bfIxBoundLeaf = 0;
  pCur->bfIx = 0;
  pBf = btreeGetBfCache(pCur->pBt);
  if( pBf ) pBf->nMergeScans++;
  return 1;
#else
  (void)pCur;
  return 0;
#endif
}

/*
** Merge eligibility predicate with no side effects — used by sqlite3BtreeCount
** to decide between the (merge-blind) page-walk count and a merged First/Next
** scan.  Returns 0 in every non-buffering build.
*/
int sqlite3BfBtreeCanMergeScan(BtCursor *pCur){
#if defined(SQLITE_BF_INSERT_BUFFERING) && !defined(SQLITE_BF_NO_MERGE_SCAN)
  return bfScanCanMerge(pCur);
#else
  (void)pCur;
  return 0;
#endif
}

/*
** Pre-scan flush: materialise any BFOP_INSERT records for the table about
** to be scanned into the base B-tree pages, so the scan sees all rows.
**
** Called from sqlite3BtreeFirst (before AND after moveToRoot), sqlite3BtreeNext,
** and sqlite3BtreeCount. The cursor eState may be CURSOR_INVALID when called
** before moveToRoot — this is intentional: the base B-tree may be completely
** empty while the BF mini-page holds buffered inserts that haven't been applied.
** The bMergingActive guard prevents re-entrant calls.
**
** Forward full scans skip this flush (sqlite3BtreeFirst calls
** sqlite3BfBtreeBeginMergeScan instead and merge-iterates); every other scan
** entry point (LAST, COUNT, range-seek positioning) still flushes here.
**
** Returns 1 if a dirty flush was performed (caller should re-root the cursor),
** 0 otherwise.
*/
int sqlite3BfBtreePrepareForScan(BtCursor *pCur){
  BtShared *pBt;
  BfCache  *pBf;

  /* pBt and pBtree must be set (they are at cursor creation time).
  ** eState is NOT required to be CURSOR_VALID — callers invoke this
  ** before the first moveToRoot() to handle the empty-base-btree case. */
  if( !pCur || !pCur->pBt ) return 0;

  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return 0;
  if( pBf->bMergingActive ) return 0;

  /* Flush ALL dirty mini-pages of this table before the scan.  Mini-pages are
  ** keyed by leaf (Phase 1); a table's dirty rows can be spread across many
  ** leaves.  Forward full scans skip this via sqlite3BfBtreeBeginMergeScan and
  ** merge-iterate instead (Stage 2.2); range seeks, LAST and COUNT keep it.
  ** Safe with any cursor state — saveAllCursors is a no-op for CURSOR_INVALID. */
  return bfFlushTableDirty(pBf, pCur->pBtree, pCur->pgnoRoot)>0 ? 1 : 0;
}

/*
** Flush-capable dirty eviction (M1).
**
** The ring's FIFO sweep refuses to reclaim a mini-page that still holds
** unapplied BFOP_INSERT/BFOP_DELETE records (evictCallback, case 3) — it has no
** Btree handle, no write transaction, and it runs INSIDE the allocator, so it
** cannot flush there without re-entering the allocator.  The sweep therefore
** aborts at the first dirty slab and the allocation fails; before this, the
** caller simply fell back to a base-page write and the ring stayed stuck behind
** that one leaf for the rest of the transaction.
**
** evictCallback records the offending leaf in pBf->pgnoEvictStall.  This is the
** drain, and it is called from sqlite3BtreeInsert — which has a cursor, a Btree,
** and a write transaction, and is outside any cache iteration.  Flushing a leaf
** of a DIFFERENT table than the cursor's is fine and is exactly what commit
** already does (bfFlushAllCallback walks every dirty leaf using each slab's own
** rootPgno).
**
** Returns 1 if a mini-page was flushed, in which case the CALLER MUST RE-SEEK:
** bfFlushOneMiniPage replays through its own cursor and can rebalance.  That is
** the same contract sqlite3BfBtreeFlushTableForMutation already has.
**
** Note the cost: flushing converts buffered records into base-page writes, so
** this spends WAL page frames to buy ring capacity.  It is close to neutral —
** the fallback it replaces also wrote a base page, just for the current record
** instead of the stalled leaf, and left every later insert paying too — but
** `pg frames/commit` moves, so report it beside these counters.
*/
/*
** Single-leaf merges and sibling rebalances (2026-10-13).
**
** A merge of ONE leaf's mini-page (merge-on-eviction above, merge-on-full
** below) applies its records through a cursor, and an insert there can run
** balance_nonroot over up to three sibling leaves.  If a sibling also holds
** DIRTY records, those stay keyed to the sibling while the balance may move
** their base cells next door: a point read then descends to the new leaf, finds
** no record there, and returns the base cell's OLDER value.  The table flush
** the mutation paths use never has this problem (every dirty leaf of the table
** is merged in the same sweep), which is why it was the only merge for so long.
**
** sqlite3BfBtreeForgetPage counts exactly that event (nDirtyBalance: a balance
** reached a dirty leaf other than the one being merged, outside a sweep).  When
** it moved, finish the job with the table sweep before anything reads: it
** applies every dirty record by rowid from the root, so a misplaced record lands
** where its key lives now, and the stale copies are dropped (BF_MINI_F_STALE).
** Measured rare (0 in a 30,000-commit run with a 256 KiB ring and 385 single-
** leaf merges), but it must be impossible, not rare.
*/
/*
** 2026-10-17: the sweep need not be the TABLE.  A misplaced record can only sit
** on a sibling the balance reached, and ForgetPage lists those (aMisplaced):
** merging each of them applies its records by rowid from the root, which is
** all the sweep did for them; a leaf the balance did not reach has nothing
** misplaced.  A sibling's own merge can balance again, so repeat until the list
** stays empty.  Overflow, a foreign root, a protected slab or too many rounds
** fall back to the table sweep.  Under BEGIN CONCURRENT every leaf the table
** sweep wrote was a page-level conflict for every transaction that had read
** it: with 8 writers, 149 of 220 page flushes in an mwriter run.
*/
static u64 bfMisplacedBegin(BfCache *pBf){
  pBf->nMisplaced = 0;
  pBf->bMisplacedOverflow = 0;
  return pBf->nDirtyBalance;
}
static void bfEscalateIfMisplaced(BfCache *pBf, Btree *pBtree, Pgno root,
                                  u64 nBalBefore){
  int iRound;
  if( pBf->nDirtyBalance==nBalBefore ) return;
  pBf->nLeafMergeEscalate++;
  for(iRound=0; iRound<8 && !pBf->bMisplacedOverflow; iRound++){
    u32 a[32];
    int n = pBf->nMisplaced, i, bTable = 0;
    if( n==0 ) return;                     /* every misplaced leaf merged */
    memcpy(a, pBf->aMisplaced, sizeof(u32)*(size_t)n);
    pBf->nMisplaced = 0;
    for(i=0; i<n && !bTable; i++){
      BfMapEntry *pEntry = sqlite3BfMapLookup(pBf, a[i]);
      BfMiniPage *pMini;
      if( pEntry==0 || pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) continue;
      pMini = (BfMiniPage*)pEntry->pPage;
      if( !sqlite3BfMiniPageIsDirty(pMini) ) continue;     /* merged meanwhile */
      if( (Pgno)pMini->rootPgno!=root || (void*)pMini==pBf->pEvictProtect ){
        bTable = 1;
        break;
      }
      if( bfFlushOneMiniPage(pBf, pBtree, root, pMini)!=SQLITE_OK ) bTable = 1;
    }
    if( bTable ) break;
  }
  pBf->nMisplaced = 0;
  pBf->bMisplacedOverflow = 0;
  pBf->nEscalateTable++;
  bfFlushTableDirty(pBf, pBtree, root);
}

/*
** Merge-on-full (2026-10-13), as ../bf-tree does: when a buffered write is
** refused because the target leaf's OWN mini-page is full of dirty records,
** merge that one mini-page into its leaf and let the caller re-seek and buffer
** again.  The fallback before this materialised the WHOLE table (~2,500 dirty
** leaves on a 100k-row update workload, 9% of the writer's CPU and most of its
** page frames) to make room for one record.
**
** Returns 1 if the leaf was merged (the caller MUST re-seek: the merge can
** rebalance), else 0 and the caller keeps its old fallback.  Declines when a
** merge cannot help: the record can never fit a mini-page, the leaf's mini-page
** is clean (the write path compacts clean records itself), or the cursor is not
** on a leaf of a known table.  Ablation: SQLITE_BF_NO_LEAF_MERGE.
*/
int sqlite3BfBtreeMergeFullLeaf(BtCursor *pCur, int nData){
#if defined(SQLITE_BF_NO_LEAF_MERGE)
  UNUSED_PARAMETER(pCur);
  UNUSED_PARAMETER(nData);
  return 0;
#else
  BfCache *pBf;
  BfMapEntry *pEntry;
  BfMiniPage *pMini;
  u32 leaf;
  u64 nBal;
  int bAtCap;
  if( !pCur || !pCur->pBt || !pCur->pBtree || !pCur->curIntKey ) return 0;
  if( pCur->pgnoRoot<=1 ) return 0;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return 0;
  if( pCur->pBtree->inTrans!=TRANS_WRITE
   || pBf->bBypassActive || pBf->bMergingActive ) return 0;
  if( !bfDirtyRecordFits(pBf, nData) ) return 0;
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return 0;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( !pEntry || pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ) return 0;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( !sqlite3BfMiniPageIsDirty(pMini) ) return 0;
  if( (void*)pMini==pBf->pEvictProtect ) return 0;
  if( pMini->rootPgno!=(u32)pCur->pgnoRoot ) return 0;
  /* Merged because it cannot grow, not because the ring had no room. */
  bAtCap = pMini->nodeSize>=BF_MAX_MINI_GROW;
  nBal = bfMisplacedBegin(pBf);
  if( bfFlushOneMiniPage(pBf, pCur->pBtree, pCur->pgnoRoot, pMini)!=SQLITE_OK ){
    return 0;
  }
  pBf->nLeafMerge++;
#if !defined(SQLITE_BF_NO_FULL_PAGE) && !defined(SQLITE_BF_NO_WRITE_FULL_PAGE)
  /* M2a: the reference now caches the whole leaf (write_load_full_page).  The
  ** page is dirty until this transaction commits; sqlite3BfFullPageCapture
  ** copies it when it is released clean. */
  if( bAtCap && (pEntry = sqlite3BfMapLookup(pBf, leaf))!=0 ){
    pEntry->bWantFull = 1;
    pBf->nFullWant++;
  }
#else
  UNUSED_PARAMETER(bAtCap);
#endif
  bfEscalateIfMisplaced(pBf, pCur->pBtree, pCur->pgnoRoot, nBal);
  return 1;
#endif
}

int sqlite3BfBtreeRelieveEvictStall(BtCursor *pCur){
#if defined(SQLITE_BF_NO_DIRTY_EVICT)
  UNUSED_PARAMETER(pCur);
  return 0;
#else
  BfCache *pBf;
  int nMerged;

  if( !pCur || !pCur->pBt || !pCur->pBtree ) return 0;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf || pBf->pgnoEvictStall==0 ) return 0;

  /* bfFlushOneMiniPage writes base pages, so it needs a write transaction, and
  ** it must not run inside another flush replay or a merge scan. */
  if( pCur->pBtree->inTrans!=TRANS_WRITE
   || pBf->bBypassActive || pBf->bMergingActive ){
    pBf->pgnoEvictStall = 0;
    pBf->nDirtyEvictRefused++;
    return 0;
  }

  /* Item 3 (2026-10-06): merge on eviction, as ../bf-tree does.  Its eviction
  ** callback merges a dirty mini-page into its base leaf and moves on
  ** (tree.rs:1543-1602, try_merge_mini_page); ours cannot -- evictCallback has
  ** no Btree and runs inside the allocator -- so it records the leaf that
  ** stopped the sweep and the write path merges it here, where there is a
  ** cursor and a write transaction.  ONE leaf per stall, like the reference,
  ** not the whole table (the M1 version flushed the stalled leaf's TABLE: on a
  ** single-table update workload that materialised every buffered row at every
  ** stall).  After each merge the sweep runs again, and a run of dirty slabs at
  ** the head is merged leaf by leaf, up to BF_EVICT_MERGE_MAX.
  **
  ** Measured before this change (results/dirty_probe, update=100, unified pool,
  ** 32 MiB): 24,101 stalled sweeps, 24,053 allocations with no room and 9,141
  ** update fallbacks to page writes -- the relief was wired to the INSERT path
  ** only, so buffered UPDATEs (D3) never reached it. */
  for(nMerged=0; nMerged<BF_EVICT_MERGE_MAX; ){
    BfMapEntry *pEntry;
    BfMiniPage *pMini;
    u32 pgnoStall = pBf->pgnoEvictStall;

    pBf->pgnoEvictStall = 0;        /* every path below consumes the stall */
    if( pgnoStall==0 ) break;
    pEntry = sqlite3BfMapLookup(pBf, pgnoStall);
    if( pEntry==0 || pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) break;
    pMini = (BfMiniPage*)pEntry->pPage;
    if( !sqlite3BfMiniPageIsDirty(pMini) ) break;           /* flushed meanwhile */
    /* The slab a caller is mid-copy of must never be flushed out from under
    ** it (same hazard pEvictProtect exists for). */
    if( (void*)pMini == pBf->pEvictProtect ) break;
    /* Not the leaf the cursor is about to buffer INTO: merging it only to
    ** re-dirty it at once is self-defeating (efficiency, not correctness). */
    if( pgnoStall==bfCursorLeafPgno(pCur) ){
      pBf->nDirtyEvictRefused++;
      break;
    }
    /* WAL v2 restores rootPgno during recovery; keep the guard as corruption
    ** containment -- a replay cursor must never open on an unknown root. */
    if( pMini->rootPgno<=1 ){
      pBf->nDirtyEvictRefused++;
      break;
    }
    {
      u64 nBal = bfMisplacedBegin(pBf);
      Pgno root = (Pgno)pMini->rootPgno;
      if( bfFlushOneMiniPage(pBf, pCur->pBtree, root, pMini)!=SQLITE_OK ){
        pBf->nDirtyEvictRefused++;
        break;
      }
      bfEscalateIfMisplaced(pBf, pCur->pBtree, root, nBal);
    }
    /* Re-look-up: the replay may have rebalanced and re-pointed the entry. */
    pEntry = sqlite3BfMapLookup(pBf, pgnoStall);
    if( pEntry && pEntry->locType==BF_LOC_MINI && pEntry->pPage
     && sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage) ){
      pBf->nDirtyEvictRefused++;      /* nothing applied; still stuck */
      break;
    }
    nMerged++;
    pBf->nDirtyEvictFlush++;
    /* Let the sweep advance past the now-clean slab; a further dirty slab
    ** behind it sets a new stall and is merged on the next iteration. */
    (void)sqlite3BfCacheEvict(pBf, BF_EVICT_BATCH_MAX_ENTRIES);
  }
  pBf->pgnoEvictStall = 0;
  return nMerged>0;
#endif
}

#if defined(SQLITE_BF_INSERT_BUFFERING)
/*
** Merge-scan primitive (Stage 2.2).  Starting at sorted index *pIx in the
** mini-page of leaf `leaf`, find the next buffered BFOP_INSERT record.  On
** success: copies the record value into pBuf (capacity nCap), writes its rowid
** to *pRowid and value length to *pnVal, sets *pIx to the index AT which the
** insert was found (the caller advances past it only when it actually emits
** the record), and returns 1.  Returns 0 when no further INSERT records exist
** (and sets *pIx to the record count).  Returns -1 if the leaf's mini-page has
** vanished/changed or a value does not fit pBuf — the caller must then bail to
** the flush-restart fallback.
**
** Clean records (BFOP_CACHE/BFOP_PHANTOM) are skipped: a CACHE duplicates an
** existing base cell and a PHANTOM marks a confirmed-absent key, so neither
** contributes a row the base scan does not already produce (or correctly
** omit).  The map is re-looked-up on every call — a mini-page pointer is never
** cached across cursor steps because eviction/rebalance can free it.
*/
/*
** Re-find a merge cursor's position from its key bound (BtCursor.bfIxBound):
** forward, the first record with rowid >= bound; reverse, the last with
** rowid <= bound (-1 if none).  Records are sorted by encoded rowid, whose
** byte order is rowid order (bfEncodeRowid).  -2 on a malformed record.
*/
static int bfMergeIxFromBound(BfMiniPage *pMini, i64 bound, int bFwd){
  int lo = 0, hi = sqlite3BfMiniPageCount(pMini);   /* first index with key>bound-ish */
  while( lo<hi ){
    int mid = (lo+hi)/2;
    const u8 *pKey, *pVal; int nKey, nVal; u8 op; i64 k;
    if( !sqlite3BfMiniPageAt(pMini, mid, &pKey, &nKey, &pVal, &nVal, &op)
     || nKey!=8 ){
      return -2;
    }
    k = bfDecodeRowid(pKey);
    if( bFwd ? (k<bound) : (k<=bound) ) lo = mid+1; else hi = mid;
  }
  return bFwd ? lo : lo-1;
}

int sqlite3BfBtreeMergeNextInsert(
  BtCursor *pCur, Pgno leaf, int *pIx, i64 *pRowid, void *pBuf, int nCap,
  int *pnVal
){
  BtShared   *pBt;
  BfCache    *pBf;
  BfMapEntry *pEntry;
  BfMiniPage *pMini;
  int ix, n;

  if( !pCur || !pCur->pBt ) return -1;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return -1;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( !pEntry || pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ){
    *pIx = 0;
    return 0;                 /* no mini-page on this leaf ⇒ no inserts */
  }
  pMini = (BfMiniPage*)pEntry->pPage;
  n = sqlite3BfMiniPageCount(pMini);
  if( pCur->bfIxBoundLeaf==leaf ){
    ix = bfMergeIxFromBound(pMini, pCur->bfIxBound, 1);
    if( ix<-1 ) return -1;
    *pIx = ix;
  }
  for(ix=*pIx; ix<n; ix++){
    const u8 *pKey, *pVal;
    int nKey, nVal;
    i64 r = 0;
    u8 op;
    if( !sqlite3BfMiniPageAt(pMini, ix, &pKey, &nKey, &pVal, &nVal, &op) ){
      return -1;
    }
    if( op!=BFOP_INSERT ) continue;       /* skip clean cache/phantom records */
    if( nKey!=8 || nVal>nCap ) return -1; /* unexpected ⇒ bail */
    r = bfDecodeRowid(pKey);
    *pRowid = r;
    if( nVal>0 ) memcpy(pBuf, pVal, nVal);
    *pnVal = nVal;
    *pIx = ix;                            /* report the found index */
    pCur->bfIxBound = r;                  /* not consumed yet: bound = it */
    pCur->bfIxBoundLeaf = leaf;
    pBf->nMergeInserts++;
    return 1;
  }
  *pIx = n;
  pCur->bfIxBoundLeaf = 0;
  return 0;
}

/*
** Merge-scan primitive (Stage 2.4) — the reverse twin of
** sqlite3BfBtreeMergeNextInsert.  Starting at sorted index *pIx in the
** mini-page of leaf `leaf` and walking DOWN, find the previous buffered
** BFOP_INSERT record.  *pIx may be any int on entry: it is clamped to the last
** record index, so a caller starting at the leaf's end passes INT_MAX; a
** negative *pIx means "already exhausted" and returns 0 immediately.
**
** On success: copies the value into pBuf, writes the rowid/value length, sets
** *pIx to the index AT which the insert was found, returns 1.  Returns 0 when
** no earlier INSERT exists (and sets *pIx to -1).  Returns -1 on the same bail
** conditions as the forward routine (mini-page gone/changed, value too big).
*/
int sqlite3BfBtreeMergePrevInsert(
  BtCursor *pCur, Pgno leaf, int *pIx, i64 *pRowid, void *pBuf, int nCap,
  int *pnVal
){
  BtShared   *pBt;
  BfCache    *pBf;
  BfMapEntry *pEntry;
  BfMiniPage *pMini;
  int ix, n;

  if( !pCur || !pCur->pBt ) return -1;
  if( *pIx<0 ) return 0;                /* exhausted below index 0 */
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return -1;
  pEntry = sqlite3BfMapLookup(pBf, leaf);
  if( !pEntry || pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ){
    *pIx = -1;
    return 0;                 /* no mini-page on this leaf ⇒ no inserts */
  }
  pMini = (BfMiniPage*)pEntry->pPage;
  n = sqlite3BfMiniPageCount(pMini);
  ix = *pIx;
  if( pCur->bfIxBoundLeaf==leaf ){
    ix = bfMergeIxFromBound(pMini, pCur->bfIxBound, 0);
    if( ix<-1 ) return -1;
  }
  if( ix>n-1 ) ix = n-1;                /* clamp the "start at the end" entry */
  for(; ix>=0; ix--){
    const u8 *pKey, *pVal;
    int nKey, nVal;
    i64 r = 0;
    u8 op;
    if( !sqlite3BfMiniPageAt(pMini, ix, &pKey, &nKey, &pVal, &nVal, &op) ){
      return -1;
    }
    if( op!=BFOP_INSERT ) continue;       /* skip clean cache/phantom records */
    if( nKey!=8 || nVal>nCap ) return -1; /* unexpected ⇒ bail */
    r = bfDecodeRowid(pKey);
    *pRowid = r;
    if( nVal>0 ) memcpy(pBuf, pVal, nVal);
    *pnVal = nVal;
    *pIx = ix;                            /* report the found index */
    pCur->bfIxBound = r;                  /* not consumed yet: bound = it */
    pCur->bfIxBoundLeaf = leaf;
    pBf->nMergeInserts++;
    return 1;
  }
  *pIx = -1;
  pCur->bfIxBoundLeaf = 0;
  return 0;
}

/*
** Merge-scan bail (Stage 2.2).  Flush every dirty mini-page of the cursor's
** table to the base tree and clear the cursor's merge state, so the scan can
** continue as a plain base-tree walk (all buffered rows are now real cells).
** Called from the safe restore point (btreeRestoreCursorPosition) when a merge
** cursor was saved, and on the rare in-step bail.  Returns 1 if a flush
** occurred, 0 otherwise.
*/
int sqlite3BfBtreeMergeBail(BtCursor *pCur){
  BtShared *pBt;
  BfCache  *pBf;
  int wasMerge;
  int n = 0;
  if( !pCur ) return 0;
  wasMerge = pCur->bfMerge;
  pCur->bfMerge = 0;
  pCur->bfMergeRev = 0;
  pCur->bfOnMini = 0;
  pCur->bfBaseDone = 0;
  pCur->bfMergeLeaf = 0; pCur->bfIxBoundLeaf = 0;
  pCur->bfIx = 0;
  if( !pCur->pBt ) return 0;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return 0;
  if( wasMerge ) pBf->nMergeBail++;     /* count merge scans that fell back */
  n = bfFlushTableDirty(pBf, pCur->pBtree, pCur->pgnoRoot);
  return n>0 ? 1 : 0;
}
#endif /* SQLITE_BF_INSERT_BUFFERING */

/*
** Check existence of a record in the BF cache for rowid tables.
** Returns: 1=found(INSERT/CACHE), 2=tombstoned(DELETE/PHANTOM), 0=not in BF
*/
int sqlite3BfBtreeRecordExists(
  BtCursor *pCur,
  const void *pKey,
  int nKey
){
  BtShared *pBt;
  BfCache  *pBf;
  u8        keyBuf[8];
  int       nBuf = 0, rc;
  u32       leaf;

  if( !pCur || !pCur->pBt ) return -1;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return -1;

  /* Key by the leaf the cursor descended to; if it is not on a leaf, report
  ** "not cached" so the base page stays authoritative. */
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return 0;

  /* Rowid is passed as raw bytes; re-encode canonically. */
  if( nKey==sizeof(i64) ){
    i64 rowid;
    memcpy(&rowid, pKey, sizeof(i64));
    bfEncodeRowid(rowid, keyBuf);
    pKey = keyBuf;
    nKey = 8;
  }

  rc = sqlite3BfRecordRead(pBf, leaf, pKey, nKey, 0, &nBuf);
  if( rc==BF_OK ){     pBf->nMiniPageHit++;  return 1; }
  if( rc==BF_DELETED ){ pBf->nMiniPageHit++; return 2; }
  pBf->nMiniPageMiss++;
  return 0;
}

/*
** Descent shortcut (Stage 1.6).  During a table descent, just before the
** cursor would read the leaf page `chldPg`, ask whether that leaf holds a
** CLEAN cached copy of the row for `intKey`.  If so the caller can serve the
** row directly from the BF mini-page and skip the (possibly cold) leaf read.
**
** Returns 1 ONLY for a clean BFOP_CACHE hit.  A dirty buffered insert, a
** tombstone/phantom (BF_DELETED), or a miss all return 0 so the caller falls
** through to the normal full descent (and its existing dirty-flush logic).
**
** Soundness: the map only ever stores mini-pages under leaf pgnos, and a
** leaf's mini-page is forgotten when the page is freed (freePage2->ForgetPage,
** auto-vacuum disabled), so a BF_LOC_MINI entry for chldPg means chldPg is the
** current correct leaf for intKey and the cached bytes are authoritative.
** Interior pgnos are never in the map, so this only ever fires at the true
** leaf edge.
*/
/* X1: saturating per-leaf hit/miss tallies (BfMapEntry.nAdHit/nAdMiss),
** aged into RATES: a global epoch advances every BF_ADAPTIVE_EPOCH tallies and
** an entry's counts halve once per epoch elapsed since it was last touched.
** Without aging (first probe) any leaf eventually crossed the threshold, and
** scrambled zipf went 0.473 -> 0.615 device reads/op.  Halving both on
** saturation keeps the ratio. */
#ifndef BF_ADAPTIVE_EPOCH
# define BF_ADAPTIVE_EPOCH 65536
#endif
static void bfAdaptiveTally(BfCache *pBf, BfMapEntry *pEntry, int bHit){
  u8 nAge;
  if( sqlite3BfCacheAdaptiveFull()<=0 ) return;
  if( ++pBf->nAdTick>=BF_ADAPTIVE_EPOCH ){
    pBf->nAdTick = 0;
    pBf->iAdEpoch++;
  }
  nAge = (u8)(pBf->iAdEpoch - pEntry->nAdEpoch);
  if( nAge ){
    if( nAge>=8 ){ pEntry->nAdHit = 0; pEntry->nAdMiss = 0; }
    else{ pEntry->nAdHit >>= nAge; pEntry->nAdMiss >>= nAge; }
    pEntry->nAdEpoch = pBf->iAdEpoch;
  }
  if( pEntry->nAdHit==255 || pEntry->nAdMiss==255 ){
    pEntry->nAdHit >>= 1;
    pEntry->nAdMiss >>= 1;
  }
  if( bHit ) pEntry->nAdHit++; else pEntry->nAdMiss++;
}

int sqlite3BfBtreeDescentServe(BtCursor *pCur, Pgno chldPg, i64 intKey,
                               void *pBuf, int *pnBuf, int *pAbsent){
  BtShared   *pBt;
  BfCache    *pBf;
  BfMapEntry *pEntry;
  BfMiniPage *pMini;
  u8          keyBuf[8];
  int         rc;

  if( !pCur || !pCur->pBt || chldPg<=1 || !pBuf || !pnBuf || *pnBuf<=0 ) return 0;
  if( !pCur->curIntKey ) return 0;              /* rowid tables only */
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return 0;
  /* Never shortcut while a bypass/merge replay is mutating the base tree, or
  ** while suppressed (range-seek / materialise re-descent), or when this
  ** cursor's caller needs the physical leaf (bfNoServe). */
  if( pBf->bBypassActive || pBf->bMergingActive || pBf->bShortcutSuppressed ){
    return 0;
  }
  if( pCur->bfNoServe ) return 0;
  if( (pCur->curFlags & BTCF_WriteFlag)!=0 ){
    /* D3c (2026-12-22): a write cursor's point seek is served too, so an
    ** UPDATE (or DELETE) of a cached row never reads its leaf: the write goes
    ** back to the same mini-page (sqlite3BfBtreeUpdateCell keys by bfLeaf).
    ** Only where that write can be buffered -- otherwise the leaf is needed
    ** anyway and a serve only adds a second descent.  Not for a blob handle
    ** (it patches the base cell), nor under BEGIN CONCURRENT, whose page-level
    ** validation wants the leaf in the read set (as for blind inserts). */
#if defined(SQLITE_BF_INSERT_BUFFERING) && !defined(SQLITE_BF_NO_UPDATE_BUFFER) \
 && !defined(SQLITE_BF_NO_WRITE_SERVE)
    if( pCur->pgnoRoot<=1 || (pCur->curFlags & BTCF_Incrblob)!=0 ) return 0;
    if( !bfWriteBufferOk(pBt) ) return 0;
# ifdef SQLITE_BF_CONCURRENT
    if( pBt->bfRsActive ) return 0;
# endif
#else
    return 0;
#endif
  }

  pEntry = sqlite3BfMapLookup(pBf, chldPg);
  if( !pEntry || pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ){
    *pAbsent = 1;             /* no mini-page: no record of any kind */
    return 0;
  }
  pMini = (BfMiniPage*)pEntry->pPage;

  /* ONE search, and it copies.  This used to be a probe that searched without a
  ** buffer followed by a serve that searched again with one -- three map
  ** lookups and two binary searches per served read, and two nMiniPageHit
  ** increments for one hit, which inflated the reported record hit rate. */
  bfEncodeRowid(intKey, keyBuf);
  rc = sqlite3BfMiniPageSearch(pMini, keyBuf, 8, pBuf, pnBuf);
  if( rc!=BF_OK ){
    /* BF_DELETED (tombstone/phantom) or miss: let the real descent decide. */
    if( rc==BF_DELETED ) pBf->nMiniPageHit++;
    else{
      pBf->nMiniPageMiss++; *pAbsent = 1;
      bfAdaptiveTally(pBf, pEntry, 0);
    }
    return 0;
  }
  pBf->nMiniPageHit++;
  bfAdaptiveTally(pBf, pEntry, 1);
  /* Served from the mini-page: second chance if the head is closing on it.
  ** pMini is dead from here -- the value is already in the caller's buffer. */
  sqlite3BfCacheCopyOnAccess(pBf, pEntry);
  return 1;
}


/*
** H2 probe memo (btreeInt.h, BtCursor.bfAbsentLeaf).  NoteAbsent records that
** the descent shortcut found no record for intKey in leaf's mini-page;
** KnownAbsent is true while that still holds, i.e. the cursor asks about the
** same (leaf, key) and no sqlite3BfRecordWrite has run since.  A record can
** only appear through that function (mark-clean and copies rewrite existing
** keys), so the memo is exact, not a heuristic.
*/
#if !defined(SQLITE_BF_NO_DESCENT_SHORTCUT) && !defined(SQLITE_BF_NO_PROBE_MEMO)
void sqlite3BfBtreeNoteAbsent(BtCursor *pCur, Pgno leaf, i64 intKey){
  BfCache *pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ){ pCur->bfAbsentLeaf = 0; return; }
  pCur->bfAbsentLeaf = leaf;
  pCur->bfAbsentKey = intKey;
  pCur->bfAbsentGen = pBf->nInsertGen;
  pBf->nProbeMemo++;
}
#endif
int sqlite3BfBtreeKnownAbsent(BtCursor *pCur, Pgno leaf, i64 intKey){
  BfCache *pBf;
  if( pCur->bfAbsentLeaf==0 || pCur->bfAbsentLeaf!=leaf
   || pCur->bfAbsentKey!=intKey ){
    return 0;
  }
  pBf = btreeGetBfCache(pCur->pBt);
  return pBf!=0 && pBf->nInsertGen==pCur->bfAbsentGen;
}

/*
** Per-cursor scratch (the buffer a BF-served row's payload is copied into).
** A point-read statement opens and closes its cursor on every execution, so
** a scratch allocated per cursor was one 4 KiB malloc+free per read (2% of
** point-read cycles, 2026-09-30 profile).  The cache keeps one spare across
** cursor lifetimes.  Get returns SQLITE_OK with pCur->pBfScratch holding
** BF_MAX_MINI_PAGE bytes, or SQLITE_NOMEM; Put releases the cursor's buffer.
*/
int sqlite3BfBtreeScratchGet(BtCursor *pCur){
  BfCache *pBf;
  char *p;
  if( pCur->nBfScratch>=(int)BF_MAX_MINI_PAGE ) return SQLITE_OK;
  pBf = btreeGetBfCache(pCur->pBt);
  if( pBf && pBf->pSpareScratch && pCur->pBfScratch==0 ){
    pCur->pBfScratch = pBf->pSpareScratch;
    pBf->pSpareScratch = 0;
  }else{
    p = sqlite3_realloc(pCur->pBfScratch, (int)BF_MAX_MINI_PAGE);
    if( p==0 ) return SQLITE_NOMEM_BKPT;
    pCur->pBfScratch = p;
  }
  pCur->nBfScratch = (int)BF_MAX_MINI_PAGE;
  return SQLITE_OK;
}
void sqlite3BfBtreeScratchPut(BtCursor *pCur){
  BfCache *pBf = pCur->pBfScratch ? btreeGetBfCache(pCur->pBt) : 0;
  if( pBf && pBf->pSpareScratch==0 && pCur->nBfScratch==(int)BF_MAX_MINI_PAGE ){
    pBf->pSpareScratch = pCur->pBfScratch;
  }else{
    sqlite3_free(pCur->pBfScratch);
  }
  pCur->pBfScratch = 0;
  pCur->nBfScratch = 0;
}

/*
** Descent shortcut fast read: copy the clean cached record for the BF-served
** cursor's leaf key into pBuf (capacity nCap) in a SINGLE mini-page read, and
** return the record length (>=0).  Returns -1 on miss/tombstone/oversize.  Used
** by the serve path to avoid a separate size probe + fetch (two reads).
*/
int sqlite3BfBtreeReadCachedRecord(BtCursor *pCur, void *pBuf, int nCap){
  BtShared *pBt;
  BfCache  *pBf;
  u32       leaf;
  u8        keyBuf[8];
  int       nBuf = nCap, rc;

  if( !pCur || !pCur->pBt || !pCur->curIntKey || !pBuf || nCap<=0 ) return -1;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return -1;
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return -1;
  bfEncodeRowid(pCur->info.nKey, keyBuf);
  rc = sqlite3BfRecordRead(pBf, leaf, keyBuf, 8, pBuf, &nBuf);
  if( rc!=BF_OK ) return -1;        /* miss or BF_DELETED */
  if( nBuf>nCap ) return -1;        /* record larger than buffer: refuse */
  return nBuf;
}

/*
** Materialise a BF-served (BTCF_BfLeaf) cursor back onto its physical leaf
** page, by clearing the flag and re-running the descent with the shortcut
** suppressed.  Used by stepping paths (Next/Prev) that must operate on a real
** leaf.  No-op for a cursor that is not BF-served.
**
** A clean BFOP_CACHE record always shadows a row that exists in the base tree,
** so the re-descent lands on the real cell (*pRes==0); if the row has since
** vanished the normal not-found positioning applies, which Next/Prev handle.
*/
/*
** Adjust the descent-shortcut suppression counter for the cursor's cache.
** `delta` is +1 to suppress, -1 to release.  Used by the range-seek wrapper to
** keep whole-scan seeks on the full-descent path (the shortcut is a point-read
** optimisation; a scan would just materialise on the first Next anyway).
*/
void sqlite3BfBtreeSuppressShortcut(BtCursor *pCur, int delta){
  BtShared *pBt;
  BfCache  *pBf;
  if( !pCur || !pCur->pBt ) return;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( pBf ) pBf->bShortcutSuppressed += delta;
}

int sqlite3BfBtreeMaterializeLeaf(BtCursor *pCur){
  BtShared *pBt;
  BfCache  *pBf;
  i64       rowid;
  int       rc, res = 0;

  if( !pCur || (pCur->curFlags & BTCF_BfLeaf)==0 ) return SQLITE_OK;
  rowid = pCur->info.nKey;
  /* Clear BTCF_BfLeaf AND the cached-key claim.  A BF-served cursor is parked
  ** on the PARENT interior page (the leaf was never read), yet it carries
  ** BTCF_ValidNKey + info.nKey==rowid.  Left set, sqlite3BtreeTableMoveto's
  ** "already positioned" fast path (see btree.c) returns immediately without
  ** re-descending, leaving the cursor on the interior page; a subsequent
  ** Next then moveToLeftmost's from there and walks the WHOLE leftmost leaf,
  ** yielding rows below the seek bound and duplicates.  Dropping the claim
  ** forces a genuine descent onto the physical leaf cell. */
  pCur->curFlags &= ~(BTCF_BfLeaf|BTCF_ValidNKey);
  pBt = pCur->pBt;
  pBf = pBt ? btreeGetBfCache(pBt) : 0;
  if( (pCur->curFlags & BTCF_WriteFlag)!=0 ){
    /* D3c: leave a write cursor exactly where its seek would have left it
    ** without the shortcut -- on the base cell, or parked on the leaf with the
    ** row served from its dirty record (bfOnMini), the state every write path
    ** handles.  bShortcutSuppressed would skip the parking and expose the
    ** stale base cell a dirty record shadows. */
    u8 bNoServe = pCur->bfNoServe;
    if( pBf ) pBf->nWriteServedMat++;
    pCur->bfNoServe = 1;
    rc = sqlite3BtreeTableMoveto(pCur, rowid, 0, &res);
    pCur->bfNoServe = bNoServe;
    return rc;
  }
  if( pBf ) pBf->bShortcutSuppressed++;
  rc = sqlite3BtreeTableMoveto(pCur, rowid, 0, &res);
  if( pBf ) pBf->bShortcutSuppressed--;
  return rc;
}

/*
** Index-table BF record caching was removed (Stage 0.1 of the ablation
** plan).  It was already disabled at the call sites in an earlier bugfix
** round (the IndexMoveto override and the dead index tombstone/promotion
** writes were taken out), so the serialising functions it relied on
** (formerly sqlite3BfBtreeRecordExistsIndex /
** sqlite3BfBtreeCachePhantomIndex) were unreachable.
**
** Those functions serialised an UnpackedRecord into a byte string with no
** type tags (an INTEGER and a REAL could collide), silently skipped fields
** that overflowed the fixed key buffer (two long keys collided), and used
** ambiguous NULL/empty-string encodings.  Such a non-injective key would
** make BF answer existence/phantom checks wrongly.  Re-adding index caching
** therefore requires an *injective* encoder: a type-tag byte per field,
** hard failure (refuse to cache) instead of field skipping on overflow, and
** collation-aware comparison.  Do not re-introduce the old encoder.
*/

/*
** M3 -- scan promotion (2026-10-05).  A row read by a range scan promotes no
** record: ../bf-tree's scans promote PAGES only (range_scan.rs:406/461/493,
** each guarded by should_promote_scan_page, tree.rs:466), at
** scan_promotion_rate, separate from the read rate.  Before this, every row a
** 32-row scan read was a read-promotion candidate, so scans filled the ring
** with records no point read asked for (results/dio: 182k-442k evictions at a
** 0% seek-hit rate).
**
** Here: the first row a scan reads on a leaf rolls the scan dice once for that
** leaf, and on success the clean leaf is copied in as a full page (M2), which
** the pager then serves on the leaf's next pcache miss.  A leaf with buffered
** records is left alone (sqlite3BfFullPageCreate refuses a dirty mini-page; the
** reference would merge it first, which a read transaction may not do here).
** Without full pages (SQLITE_BF_NO_FULL_PAGE) a scan promotes nothing, as in
** the reference with no full-page support.  SQLITE_BF_NO_SCAN_PROMOTION
** restores the old behaviour: scan rows promote records at the read rate.
*/
#if !defined(SQLITE_BF_NO_SCAN_PROMOTION)
static void bfScanPromoteLeaf(BtCursor *pCur, BfCache *pBf){
  MemPage *pLeaf = pCur->pPage;
  int rate;
  if( !pLeaf || !pLeaf->leaf || !pLeaf->intKey ) return;
  if( pLeaf->pgno==pCur->bfScanLeaf ) return;     /* rolled for this leaf */
  pCur->bfScanLeaf = pLeaf->pgno;
  pBf->nScanLeaves++;
  rate = sqlite3BfCacheScanPromotion();
  if( rate<=0 ) return;
  if( rate<100 ){
    u32 r = pBf->promoteRng ? pBf->promoteRng : 0x9E3779B9u;
    r ^= r<<13; r ^= r>>17; r ^= r<<5;            /* xorshift32 */
    pBf->promoteRng = r;
    if( (r%100)>=(u32)rate ) return;
  }
  /* Same rule as the M2 trigger below: copy only a page equal to what the
  ** pager would read back. */
  if( pLeaf->pDbPage->flags & (PGHDR_WRITEABLE|PGHDR_DIRTY) ) return;
  {
    u64 nBefore = pBf->nFullCreate;
    (void)sqlite3BfFullPageCreate(pBf, pLeaf->pgno, pCur->pgnoRoot,
                                  pLeaf->aData);
    if( pBf->nFullCreate!=nBefore ) pBf->nScanPromote++;
  }
}
#endif

/*
** Promote a record read from the base page into the BF cache (BFOP_CACHE).
** Probabilistic — governed by promotionRate.  A scan row goes to
** bfScanPromoteLeaf instead (M3).
*/
int sqlite3BfBtreePromoteRecord(
  BtCursor *pCur,
  const void *pKey,
  int nKey,
  const void *pData,
  int nData
){
  BtShared *pBt;
  BfCache  *pBf;

  if( !pCur || !pCur->pBt ) return SQLITE_OK;
#if defined(SQLITE_BF_INSERT_BUFFERING)
  /* Never promote while a merge scan is in flight: promotion would write a
  ** BFOP_CACHE record into the same mini-page the scan is iterating, shifting
  ** the sorted meta array under pCur->bfIx.  Suppressing it keeps the dirty
  ** mini-page stable for the duration of the scan. */
  if( pCur->bfMerge ) return SQLITE_OK;
#endif
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return SQLITE_OK;
#if !defined(SQLITE_BF_NO_SCAN_PROMOTION)
  if( pCur->bfScan ){
    bfScanPromoteLeaf(pCur, pBf);
    return SQLITE_OK;
  }
#endif

  /* Read the rate from the one place PRAGMA bf_promotion_rate writes it.
  **
  ** This used to test BfCache.promotionRate, a per-cache field that was
  ** declared and read here and assigned NOWHERE -- sqlite3MallocZero left it 0
  ** for the life of every cache, so this early-return fired on every read and
  ** read-path promotion never executed once.  The record cache was therefore
  ** populated only by writes: a read-only workload showed a 0.0% record hit
  ** rate (and the promotion sweep in results/sweeps returned six identical
  ** rows, because the knob was inert).  The field is gone; the global config
  ** value is the only source of truth, which also makes the pragma live. */
  {
    int rate = sqlite3BfCachePromotionRate();
    if( rate<=0 ) return SQLITE_OK;
    if( rate<100 ){
      u32 r = pBf->promoteRng ? pBf->promoteRng : 0x9E3779B9u;
      r ^= r<<13; r ^= r>>17; r ^= r<<5;          /* xorshift32 */
      pBf->promoteRng = r;
      if( (r%100)>=(u32)rate ) return SQLITE_OK;
    }
  }

#if !defined(SQLITE_BF_NO_FULL_PAGE)
  /* B3b: the reference's read_record_cache=false mode -- after the dice,
  ** cache the whole leaf instead of the record (tree.rs:1457).  Same rule as
  ** the M2 trigger below: only a clean page equal to what the pager would read
  ** back; a leaf with buffered records is left alone (FullPageCreate refuses). */
  if( !sqlite3BfCacheReadRecordCache() ){
    MemPage *pLeaf = pCur->pPage;
    if( pLeaf && pLeaf->leaf && pLeaf->intKey
     && (pCur->curFlags & BTCF_BfLeaf)==0
     && (pLeaf->pDbPage->flags & (PGHDR_WRITEABLE|PGHDR_DIRTY))==0 ){
      (void)sqlite3BfFullPageCreate(pBf, pLeaf->pgno, pCur->pgnoRoot,
                                    pLeaf->aData);
    }
    return SQLITE_OK;
  }
#endif

#if !defined(SQLITE_BF_NO_FULL_PAGE)
  /* X1 (experiment, off by default): a leaf whose mini-page keeps MISSING --
  ** lookups for other keys of the same leaf, i.e. spatial reuse -- is cached
  ** whole instead of growing its record cache.  Same clean-leaf rule as B3b. */
  {
    int nThresh = sqlite3BfCacheAdaptiveFull();
    MemPage *pLeaf = pCur->pPage;
    if( nThresh>0 && pLeaf && pLeaf->leaf && pLeaf->intKey
     && (pCur->curFlags & BTCF_BfLeaf)==0
     && (pLeaf->pDbPage->flags & (PGHDR_WRITEABLE|PGHDR_DIRTY))==0 ){
      BfMapEntry *pE = sqlite3BfMapLookup(pBf, pLeaf->pgno);
      if( pE && pE->locType==BF_LOC_MINI
       && pE->nAdMiss>=(u8)nThresh && pE->nAdMiss>=4*(int)pE->nAdHit ){
        u64 nBefore = pBf->nFullCreate;
        (void)sqlite3BfFullPageCreate(pBf, pLeaf->pgno, pCur->pgnoRoot,
                                      pLeaf->aData);
        if( pBf->nFullCreate!=nBefore ){
          pBf->nAdaptiveFull++;
          return SQLITE_OK;
        }
      }
    }
  }
#endif

  /* Promote into the mini-page of the leaf the row lives on. */
  {
    u32 leaf = bfCursorLeafPgno(pCur);
    int rc;
    if( leaf==0 ) return SQLITE_OK;

    /* Re-encode rowid key if passed raw. */
    if( nKey==sizeof(i64) && pCur->curIntKey ){
      u8 keyBuf[8];
      i64 rowid; memcpy(&rowid,pKey,sizeof(i64));
      bfEncodeRowid(rowid, keyBuf);
      rc = sqlite3BfRecordWrite(pBf, leaf, keyBuf, 8, pData, nData, BFOP_CACHE);
    }else{
      rc = sqlite3BfRecordWrite(pBf, leaf, pKey, nKey, pData, nData, BFOP_CACHE);
    }
    if( rc==BF_WANT_FULL ){
      /* M2: the leaf's mini-page would be as large as the leaf.  Cache the
      ** leaf itself, copied from the clean page this cursor is reading.  Not
      ** from a page this transaction has made writeable: that content is not
      ** what the pager would read back, and the copy must be exactly that. */
      MemPage *pLeaf = pCur->pPage;
      if( pLeaf && pLeaf->pgno==leaf && pLeaf->leaf && pLeaf->intKey
       && (pLeaf->pDbPage->flags & (PGHDR_WRITEABLE|PGHDR_DIRTY))==0 ){
        (void)sqlite3BfFullPageCreate(pBf, leaf, pCur->pgnoRoot, pLeaf->aData);
      }
      return SQLITE_OK;
    }
    bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
  }
  return SQLITE_OK;
}

/*
** Cache a negative lookup (phantom) for a rowid table.
*/
int sqlite3BfBtreeCachePhantom(
  BtCursor *pCur,
  const void *pKey,
  int nKey
){
  BtShared *pBt;
  BfCache  *pBf;

  if( !pCur || !pCur->pBt ) return SQLITE_OK;
  pBt = pCur->pBt;
  pBf = btreeGetBfCache(pBt);
  if( !pBf ) return SQLITE_OK;

  /* Cache the phantom on the leaf where the key would live. */
  {
    u32 leaf = bfCursorLeafPgno(pCur);
    if( leaf==0 ) return SQLITE_OK;

    /* Re-encode rowid if raw. */
    if( nKey==sizeof(i64) && pCur->curIntKey ){
      u8 keyBuf[8];
      i64 rowid; memcpy(&rowid,pKey,sizeof(i64));
      bfEncodeRowid(rowid, keyBuf);
      sqlite3BfRecordWrite(pBf, leaf, keyBuf, 8, "", 0, BFOP_PHANTOM);
      bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
      return SQLITE_OK;
    }

    sqlite3BfRecordWrite(pBf, leaf, pKey, nKey, "", 0, BFOP_PHANTOM);
    bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
  }
  return SQLITE_OK;
}

/*
** Write-through cache for a rowid record.  Called by the insert path BEFORE
** the base-page write, while the cursor is reliably positioned on the leaf the
** row belongs to (no balance has run yet).  Writing the new value here:
**   - overwrites any stale BFOP_CACHE/BFOP_PHANTOM for this rowid on the leaf
**     (so an insert after a probe-miss phantom, or an overwrite/update, can
**     never leave a stale read-cache entry — the coherence bug that a
**     post-balance write-through could not fix, since balance may move the
**     cursor off the leaf);
**   - is split-safe: if a later balance moves the row to a sibling leaf this
**     entry becomes unreachable (reads descend to the row's actual leaf and
**     re-promote from the base) rather than wrong.
** No-op when the cursor is not on a usable leaf — a later read just promotes.
*/
int sqlite3BfBtreeCacheRecord(
  BtCursor *pCur,
  i64 rowid,
  const void *pData,
  int nData
){
  BfCache *pBf;
  u32 leaf;
  u8  keyBuf[8];

  if( !pCur || !pCur->pBt || !pCur->curIntKey ) return SQLITE_OK;
  pBf = btreeGetBfCache(pCur->pBt);
  if( !pBf ) return SQLITE_OK;
  leaf = bfCursorLeafPgno(pCur);
  if( leaf==0 ) return SQLITE_OK;
  bfEncodeRowid(rowid, keyBuf);

  /* A value the cache cannot hold (too big for any mini-page, or refused
  ** below) must still EVICT the old cached copy.  This used to return early
  ** and leave it, so an UPDATE to an overflow-sized value kept serving the
  ** previous value from a promoted clean record: a lost update on plain SQL,
  ** found 2026-09-24 by bench/difftest.py once read promotion became
  ** deterministic (it had shown up in 9 of 40 runs of one script). */
  if( pData==0 || nData<=0 || nData>(int)BF_MAX_MINI_PAGE
   || sqlite3BfRecordWrite(pBf, leaf, keyBuf, 8, pData, nData, BFOP_CACHE)!=BF_OK
  ){
    BfMapEntry *pEntry = sqlite3BfMapLookup(pBf, leaf);
    u8 op = 0;
    if( pEntry && pEntry->locType==BF_LOC_MINI && pEntry->pPage
     && sqlite3BfMiniPageLookupOp((BfMiniPage*)pEntry->pPage, keyBuf, 8, &op)
     && (op==BFOP_CACHE || op==BFOP_PHANTOM)
    ){
      /* No single-record removal exists; dropping the leaf's clean records
      ** (dirty ones are kept) is correct and this path is rare. */
      (void)sqlite3BfMiniPageDropClean((BfMiniPage*)pEntry->pPage);
      pBf->nStaleCacheDrop++;
    }
    return SQLITE_OK;
  }
  bfTagLeafRoot(pBf, leaf, pCur->pgnoRoot);
  return SQLITE_OK;
}

/*
** Drop any BF mini-page mapped under pgno.  Called from freePage2 when a page
** leaves a table: its pgno may be recycled as a different leaf, so a stale
** read-cache keyed by it must not survive to serve the new page's contents.
** Goes straight to the pager's cache (not btreeGetBfCache) so it still forgets
** while a bypass flush is active; Phase 0/1 entries are all clean, so this is
** an unconditional, always-safe drop.
*/
void sqlite3BfBtreeForgetPage(BtShared *pBt, Pgno pgno){
  BfCache    *pBf;
  BfMapEntry *pEntry;

  if( !pBt || pgno<=1 ) return;
  pBf = sqlite3PagerGetBfCache(pBt->pPager);
  if( !pBf ) return;
  sqlite3BfLeafBitClear(pBf, pgno);   /* D3b: freed, so no longer a known leaf */
  sqlite3BfFullPageDrop(pBf, pgno);   /* M2: the copy describes the old page */
  pEntry = sqlite3BfMapLookup(pBf, pgno);
  if( pEntry ){                       /* X1, M2a: new page */
    pEntry->nAdHit = 0; pEntry->nAdMiss = 0; pEntry->bWantFull = 0;
  }
  if( pEntry && pEntry->locType==BF_LOC_MINI ){
    /* Drop only CLEAN mini-pages.  A dirty mini-page (buffered BFOP_INSERT /
    ** BFOP_DELETE) must never be silently dropped — that would lose data the
    ** base tree does not hold (invariant §1.3.2).  Callers (balance_nonroot,
    ** freePage2) run either:
    **   - outside a flush (bBypassActive==0): a pre-flush at the start of the
    **     mutating insert/delete has already materialised this table's dirty
    **     records, so nothing dirty remains here; OR
    **   - inside a flush replay (bBypassActive==1): the still-dirty siblings
    **     are queued in the flush-all sweep and are read out of their slabs by
    **     rowid, so leaving them keyed to a now-stale leaf is harmless (reads
    **     are bypassed until the sweep finishes).
    ** Either way, leaving a dirty mini-page in place is correct; dropping it
    ** is not. */
    if( !sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage) ){
      pEntry->locType = BF_LOC_NULL;
      pEntry->pPage   = 0;
    }else{
      if( pgno!=pBf->pgnoFlushOwner && !pBf->bMergingActive && !pBf->bSweepAll ){
        int k;
        pBf->nDirtyBalance++;
        for(k=0; k<pBf->nMisplaced && pBf->aMisplaced[k]!=pgno; k++){}
        if( k==pBf->nMisplaced ){
          if( k<(int)(sizeof(pBf->aMisplaced)/sizeof(pBf->aMisplaced[0])) ){
            pBf->aMisplaced[pBf->nMisplaced++] = pgno;
          }else{
            pBf->bMisplacedOverflow = 1;
          }
        }
      }
      /* Phase 2 makes the comment above only half true: records stay DIRTY
      ** across commits by design, so a mini-page here often IS dirty and used
      ** to be left completely untouched -- stale CLEAN records included.  Those
      ** are the dangerous ones: a clean record on a leaf that no longer owns
      ** the key answers point probes with a row that may since have been
      ** deleted (measured: a re-INSERT failing with "UNIQUE constraint failed"
      ** after a rebalance handed the range back).  Drop the clean records and
      ** keep the dirty ones, which are position-independent. */
#ifndef SQLITE_BF_NO_DROPCLEAN
      /* NOT during a flush replay: bfFlushOneMiniPage is iterating this very
      ** mini-page by index, and applying its records to the base tree is what
      ** triggered this balance.  Rewriting the page underneath that iteration
      ** shifts the meta array and makes the flush skip dirty records -- i.e.
      ** silently lose committed rows (measured before this guard went in).
      ** The flush marks the page clean when it finishes, so the stale clean
      ** records this leaves behind are dropped by the next ForgetPage. */
      if( !pBf->bBypassActive ){
        sqlite3BfMiniPageDropClean((BfMiniPage*)pEntry->pPage);
      }else{
        /* Defer: the flush finishes the job (see bfFlushOneMiniPage). */
        ((BfMiniPage*)pEntry->pPage)->flags |= BF_MINI_F_STALE;
      }
#endif
    }
  }
}

#ifdef SQLITE_DEBUG
/*
** Debug safety net for the Stage 1.5 page-lifecycle invariant: relocatePage
** (auto-vacuum) must never move a page that carries a BF mini-page, because the
** cache is keyed by pgno and relocation would orphan/corrupt it.  BF is disabled
** outright for auto-vacuum databases (btreeUsesBfCache), so this must hold; the
** assert in relocatePage catches any future regression that re-enables BF there.
** Returns 1 if a DIRTY mini-page is mapped under pgno, else 0 (clean ones are
** forgotten by relocatePage: BEGIN CONCURRENT commits renumber pages too).
*/
int sqlite3BfBtreeDebugHasDirtyMiniPage(BtShared *pBt, Pgno pgno){
  BfCache    *pBf;
  BfMapEntry *pEntry;
  if( !pBt ) return 0;
  pBf = sqlite3PagerGetBfCache(pBt->pPager);
  if( !pBf ) return 0;
  pEntry = sqlite3BfMapLookup(pBf, pgno);
  return (pEntry && pEntry->locType==BF_LOC_MINI && pEntry->pPage
          && sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage)) ? 1 : 0;
}
#endif /* SQLITE_DEBUG */

/* Index-table phantom caching (formerly sqlite3BfBtreeCachePhantomIndex)
** was removed in Stage 0.1; see the note above sqlite3BfBtreePromoteRecord
** for why and what a correct re-implementation would require. */

/*
** Cache statistics for PRAGMA bf_cache_stats.
*/
void sqlite3BfBtreeStats(
  Btree *p,
  u64 *pMiniPageHit,
  u64 *pMiniPageMiss,
  u64 *pUpgrades,
  u64 *pMerges,
  u64 *pEvictions
){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pMiniPageHit )  *pMiniPageHit  = pBf ? pBf->nMiniPageHit  : 0;
  if( pMiniPageMiss ) *pMiniPageMiss = pBf ? pBf->nMiniPageMiss : 0;
  if( pUpgrades )     *pUpgrades     = pBf ? pBf->nUpgrades     : 0;
  if( pMerges )       *pMerges       = pBf ? pBf->nMergeToBase  : 0;
  if( pEvictions )    *pEvictions    = pBf ? pBf->cb.nEvictions : 0;
}

/*
** pcache2 page-hash statistics for PRAGMA bf_cache_stats.
**
** Reported separately from mini_page_hits: the pager's BfCache IS the pcache2
** instance (see sqlite3PagerOpenBfCache), so folding xFetch hits into the
** record counters made the record-cache hit rate unreadable.
*/
void sqlite3BfBtreePageCacheStats(Btree *p, u64 *pHit, u64 *pMiss){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pHit )  *pHit  = pBf ? pBf->nPageFetchHit  : 0;
  if( pMiss ) *pMiss = pBf ? pBf->nPageFetchMiss : 0;
}

/*
** Space gauges for the record cache -- what it COSTS, next to what it saves.
** See sqlite3BfMapSpaceStats.  Reported by PRAGMA bf_cache_stats; these are
** live gauges, not cumulative counters, so a caller sampling them before and
** after a run must not difference them.
*/
void sqlite3BfBtreeSpaceStats(
  Btree *p,
  u64 *pnBatches,
  u64 *pnEntries,
  u64 *pnMiniPages,
  u64 *pnRecords,
  u64 *pnMiniBytes,
  u64 *pnCapacity
){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  sqlite3BfMapSpaceStats(pBf, pnBatches, pnEntries, pnMiniPages,
                         pnRecords, pnMiniBytes, pnCapacity);
}

/*
** Merge-scan statistics (Stage 2.2) for PRAGMA bf_cache_stats: number of
** forward scans that armed merge-iteration and number of buffered inserts the
** merge located.
*/
void sqlite3BfBtreeMergeStats(Btree *p, u64 *pScans, u64 *pInserts, u64 *pBail){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pScans )   *pScans   = pBf ? pBf->nMergeScans   : 0;
  if( pInserts ) *pInserts = pBf ? pBf->nMergeInserts : 0;
  if( pBail )    *pBail    = pBf ? pBf->nMergeBail    : 0;
}

/*
** Note that an insert on a rowid table took the base-page write path instead of
** being absorbed by a mini-page (mini-page full, cursor not on a usable leaf,
** an overwrite, or a flag combination the buffering gate excludes).  Every such
** insert costs a page-image WAL frame at commit, so the ratio
** buffered_inserts : insert_fallbacks is what the write win is made of.
*/
void sqlite3BfBtreeNoteInsertFallback(BtCursor *pCur){
  BfCache *pBf;
  if( !pCur || !pCur->pBt ) return;
  pBf = btreeGetBfCache(pCur->pBt);
  if( pBf ) pBf->nInsertFallback++;
}

/*
** Insert-path statistics (Phase 2) for PRAGMA bf_cache_stats.
*/
void sqlite3BfBtreeInsertStats(Btree *p, u64 *pBuffered, u64 *pFallback,
                               u64 *pRefused, u64 *pCompactions){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pBuffered )    *pBuffered    = pBf ? pBf->nBufferedInserts : 0;
  if( pFallback )    *pFallback    = pBf ? pBf->nInsertFallback  : 0;
  if( pRefused )     *pRefused     = pBf ? pBf->nInsertRefused   : 0;
  if( pCompactions ) *pCompactions = pBf ? pBf->nCompactions     : 0;
}

/*
** WAL write-amplification statistics (Phase 2) for PRAGMA bf_cache_stats.
** wal_record_frames = record-batch frames this connection's WAL has written;
** wal_page_frames   = 4 KB page images it had to write anyway;
** wal_commits       = commit frames (i.e. transactions) written.
** The Phase-2 write claim is page_frames/commits staying at ~1 (the commit
** frame itself) while the row data rides record frames.
*/
void sqlite3BfBtreeWalStats(Btree *p, u64 *pRecFrames, u64 *pPageFrames,
                            u64 *pCommits){
  if( pRecFrames )  *pRecFrames  = 0;
  if( pPageFrames ) *pPageFrames = 0;
  if( pCommits )    *pCommits    = 0;
  if( p && p->pBt && p->pBt->pPager ){
    sqlite3PagerBfFrameStats(p->pBt->pPager, pRecFrames, pPageFrames, pCommits);
  }
}
/* C4c: group-commit counters (deferred commits, leader fsyncs, free rides). */
void sqlite3BfBtreeGroupSyncStats(Btree *p, u64 *aOut){
  aOut[0] = aOut[1] = aOut[2] = 0;
  if( p && p->pBt && p->pBt->pPager ) sqlite3PagerBfGroupStats(p->pBt->pPager, aOut);
}
/* C4a: bytes this connection appended to the log (wal_bytes). */
u64 sqlite3BfBtreeWalBytes(Btree *p){
  if( p && p->pBt && p->pBt->pPager ) return sqlite3PagerBfLogBytes(p->pBt->pPager);
  return 0;
}

/*
** Write-back delete statistics (Stage 2.3) for PRAGMA bf_cache_stats: number of
** deletes buffered as BFOP_DELETE tombstones, and number of base cells the
** forward merge scan suppressed because of a tombstone.
*/
void sqlite3BfBtreeDeleteStats(Btree *p, u64 *pWriteBack, u64 *pTombstones){
  BfCache *pBf = 0;
  if( p && p->pBt ) pBf = btreeGetBfCache(p->pBt);
  if( pWriteBack )  *pWriteBack  = pBf ? pBf->nWriteBackDeletes : 0;
  if( pTombstones ) *pTombstones = pBf ? pBf->nMergeTombstones  : 0;
}

/* -------------------------------------------------------------------------
** Legacy apply stubs (called from bf_cache.c merge callback; noop when
** pgnoRootForFlush is not set — the real work is done by bfFlushOneMiniPage)
** ----------------------------------------------------------------------- */

int sqlite3BfBtreeApplyInsert(
  Pager *pPager, Pgno pgno,
  const void *pKey, int nKey,
  const void *pVal,  int nVal
){
  UNUSED_PARAMETER(pPager); UNUSED_PARAMETER(pgno);
  UNUSED_PARAMETER(pKey); UNUSED_PARAMETER(nKey);
  UNUSED_PARAMETER(pVal); UNUSED_PARAMETER(nVal);
  /* Real apply is handled by bfFlushOneMiniPage via the bypass cursor.
  ** sqlite3BfCacheMergeWithPager calls this only when pgnoRootForFlush is
  ** set, but that path is superseded by the direct flush above. */
  return SQLITE_OK;
}

int sqlite3BfBtreeApplyDelete(
  Pager *pPager, Pgno pgno,
  const void *pKey, int nKey
){
  UNUSED_PARAMETER(pPager); UNUSED_PARAMETER(pgno);
  UNUSED_PARAMETER(pKey); UNUSED_PARAMETER(nKey);
  return SQLITE_OK;
}


#ifdef SQLITE_BF_CONCURRENT
/* -------------------------------------------------------------------------
** C1 (2026-10-13): row-level validation for BEGIN CONCURRENT.
**
** Upstream BEGIN CONCURRENT validates at commit by PAGE: a transaction may
** commit if no page it read was written by a transaction that committed after
** its snapshot.  A buffered write changes no page -- it is a record frame -- so
** that check is blind to it: two transactions updating the same row both
** committed (bench/concurrent_conflict.c, bench/mwriter_oracle.c: a lost
** update).  It is also what removes the false conflicts page validation has on
** rows that merely share a leaf (97% of stock's refusals in mwriter_oracle).
**
** So a concurrent transaction records the key ranges it observed on BF rowid
** tables -- every seek (found or absent: an absent key is how a concurrent
** insert is caught), the span every scan covered, the whole table for count()
** -- and commit tests each RECORD op committed by others since the snapshot
** against them (sqlite3BfBtreeConcurrentValidate, called by
** sqlite3BtreeExclusiveLock right after upstream's page check).  Page frames
** keep being checked by upstream's page rule; reads BF served without reading
** the leaf mark the leaf there too (sqlite3PagerUsePage), so a page-path write
** to that leaf still conflicts.  docs/design/concurrent-engine.md section 2.
*/
#define BF_RS_MAX 8192           /* ranges per transaction before "whole db" */

static int bfRsAdd(BfCache *pBf, u32 root, i64 lo, i64 hi){
  BfRsRange *r;
  if( pBf->bRsAll ) return 0;
  if( pBf->nRs>=pBf->nRsAlloc ){
    int nNew = pBf->nRsAlloc ? pBf->nRsAlloc*2 : 64;
    BfRsRange *aNew;
    if( nNew>BF_RS_MAX ){ pBf->bRsAll = 1; return 0; }
    aNew = (BfRsRange*)sqlite3_realloc64(pBf->aRs, (u64)nNew*sizeof(BfRsRange));
    if( aNew==0 ){ pBf->bRsAll = 1; return 0; }  /* coarser, still correct */
    pBf->aRs = aNew;
    pBf->nRsAlloc = nNew;
  }
  r = &pBf->aRs[pBf->nRs++];
  r->root = root;
  r->lo = lo;
  r->hi = hi;
  return pBf->nRs;               /* 1 + index */
}

void sqlite3BfRsBegin(BtShared *pBt){
  BfCache *pBf = sqlite3PagerGetBfCache(pBt->pPager);
  if( pBf==0 || pBf->bRsActive ) return;
  pBf->bRsActive = 1;
  pBf->bRsAll = 0;
  pBf->nRs = 0;
  pBf->bConcRebase = 0;
  pBt->bfRsActive = 1;
}

void sqlite3BfRsEnd(BtShared *pBt){
  BfCache *pBf = sqlite3PagerGetBfCache(pBt->pPager);
  BtCursor *pCur;
  pBt->bfRsActive = 0;
  for(pCur=pBt->pCursor; pCur; pCur=pCur->pNext) pCur->bfRsIdx = 0;
  if( pBf ){
    pBf->bRsActive = 0;
    pBf->bRsAll = 0;
    pBf->nRs = 0;
    pBf->bConcSnap = 0;
  }
}

/*
** Record what a cursor move observed.  eOp is BF_RS_*; iKey is the sought key
** for BF_RS_SEEK; rc the move's result.  Each seek / First / Last starts a new
** range, each Next / Prev widens the cursor's current one -- to the key it
** reached, or to the end of the table when it ran off.  A seek that did not
** find its key covers the gap to wherever the cursor landed, which is the gap
** an insert would have to fill to change the answer.
*/
void sqlite3BfRsNote(BtCursor *pCur, int eOp, i64 iKey, int rc){
  BfCache *pBf = btreeGetBfCache(pCur->pBt);   /* NULL inside a flush replay */
  BfRsRange *r = 0;
  int bValid;
  i64 cur = 0;
  u32 root = (u32)pCur->pgnoRoot;
  if( pBf==0 || !pBf->bRsActive || !pCur->curIntKey || root<=1 ) return;
  if( rc!=SQLITE_OK && rc!=SQLITE_DONE ){
    pBf->bRsAll = 1;            /* unknown position: be conservative */
    return;
  }
  bValid = pCur->eState==CURSOR_VALID;
  if( bValid ) cur = sqlite3BtreeIntegerKey(pCur);
  if( pCur->bfRsIdx>0 && pCur->bfRsIdx<=pBf->nRs
   && pBf->aRs[pCur->bfRsIdx-1].root==root ){
    r = &pBf->aRs[pCur->bfRsIdx-1];
  }
  switch( eOp ){
    case BF_RS_SEEK:
      pCur->bfRsIdx = bfRsAdd(pBf, root,
          bValid && cur<iKey ? cur : iKey, bValid && cur>iKey ? cur : iKey);
      /* Served from the mini-page without reading the leaf: put the leaf in
      ** upstream's page read set, so a page-path write to it still conflicts. */
      if( (pCur->curFlags & BTCF_BfLeaf)!=0 && pCur->bfLeaf ){
        sqlite3PagerUsePage(pCur->pBt->pPager, pCur->bfLeaf);
      }
      break;
    case BF_RS_FIRST:
      pCur->bfRsIdx = bfRsAdd(pBf, root, SMALLEST_INT64,
                              bValid ? cur : LARGEST_INT64);
      break;
    case BF_RS_LAST:
      pCur->bfRsIdx = bfRsAdd(pBf, root, bValid ? cur : SMALLEST_INT64,
                              LARGEST_INT64);
      break;
    case BF_RS_NEXT:
      if( r==0 ){
        /* positioned by a path that did not record: assume it began anywhere */
        pCur->bfRsIdx = bfRsAdd(pBf, root, SMALLEST_INT64, SMALLEST_INT64);
        if( pCur->bfRsIdx==0 ) break;
        r = &pBf->aRs[pCur->bfRsIdx-1];
      }
      if( rc==SQLITE_DONE || !bValid ) r->hi = LARGEST_INT64;
      else if( cur>r->hi ) r->hi = cur;
      break;
    case BF_RS_PREV:
      if( r==0 ){
        pCur->bfRsIdx = bfRsAdd(pBf, root, LARGEST_INT64, LARGEST_INT64);
        if( pCur->bfRsIdx==0 ) break;
        r = &pBf->aRs[pCur->bfRsIdx-1];
      }
      if( rc==SQLITE_DONE || !bValid ) r->lo = SMALLEST_INT64;
      else if( cur<r->lo ) r->lo = cur;
      break;
    default: /* BF_RS_ALL */
      pCur->bfRsIdx = bfRsAdd(pBf, root, SMALLEST_INT64, LARGEST_INT64);
      break;
  }
}

/* Did this transaction observe (root, key)? */
static int bfRsHit(BfCache *pBf, u32 root, i64 key){
  int i;
  if( pBf->bRsAll ) return 1;
  for(i=0; i<pBf->nRs; i++){
    const BfRsRange *r = &pBf->aRs[i];
    if( r->root==root && r->lo<=key && key<=r->hi ) return 1;
  }
  return 0;
}

/* C3: did this transaction observe any key of [lo, hi] of table root? */
static int bfRsHitRange(BfCache *pBf, u32 root, i64 lo, i64 hi){
  int i;
  if( pBf->bRsAll ) return 1;
  for(i=0; i<pBf->nRs; i++){
    const BfRsRange *r = &pBf->aRs[i];
    if( r->root==root && r->lo<=hi && lo<=r->hi ) return 1;
  }
  return 0;
}

/* sqlite3PagerBfConcurrentScan callback: one record op another transaction
** committed after our snapshot.  Non-zero = conflict. */
typedef struct BfRsCtx BfRsCtx;
struct BfRsCtx {
  BfCache *pBf; Pager *pPager; BtShared *pBt;
  /* Other commits' ops on leaves this transaction also buffered records on:
  ** checked for fit at the end of the scan (op -2). */
  BfFitOp *aFit; int nFit, nFitAlloc;
  int bFitOom;
};

/* The mini-page of leaf, if this transaction buffered records there. */
static BfMiniPage *bfRsOurUnlogged(BfCache *pBf, u32 leaf){
  BfMapEntry *pE = sqlite3BfMapLookup(pBf, leaf);
  BfMiniPage *pMini;
  if( pE==0 || pE->locType!=BF_LOC_MINI || pE->pPage==0 ) return 0;
  pMini = (BfMiniPage*)pE->pPage;
  return (pMini->flags & BF_MINI_F_UNLOGGED)!=0 ? pMini : 0;
}

/*
** End of the commit scan.  Each leaf that another commit AND this transaction
** wrote records to since the snapshot: the union is what every later replay
** of that leaf applies, and it must fit one mini-page (sqlite3BfCacheLeafFits
** says why).  If it would not, refuse; the retry starts from a snapshot that
** has the other commit's records, sees the mini-page full and merges the leaf
** first (merge-on-full), as a single writer would have.
*/
static int bfRsFitCheck(BfRsCtx *ctx){
  int i, j;
  if( ctx->bFitOom ) return 1;
  for(i=0; i<ctx->nFit; i++){
    u32 leaf = ctx->aFit[i].leaf;
    for(j=0; j<i && ctx->aFit[j].leaf!=leaf; j++){}
    if( j<i ) continue;                      /* leaf already checked */
    if( !sqlite3BfCacheLeafFits(ctx->pBf, leaf, ctx->aFit, ctx->nFit,
                                bfRsOurUnlogged(ctx->pBf, leaf)) ){
      ctx->pBf->nConcNoFit++;
      return 1;
    }
  }
  return 0;
}

static void bfRsFitAdd(BfRsCtx *ctx, u32 leaf, const u8 *pKey, int nKey,
                       int nVal, int op){
  BfFitOp *f;
  if( ctx->nFit>=ctx->nFitAlloc ){
    int nNew = ctx->nFitAlloc ? ctx->nFitAlloc*2 : 32;
    BfFitOp *aNew = (BfFitOp*)sqlite3_realloc64(ctx->aFit, (u64)nNew*sizeof(BfFitOp));
    if( aNew==0 ){ ctx->bFitOom = 1; return; }
    ctx->aFit = aNew;
    ctx->nFitAlloc = nNew;
  }
  if( nKey>16 || nVal>0xffff ){ ctx->bFitOom = 1; return; }  /* conservative */
  f = &ctx->aFit[ctx->nFit++];
  f->leaf = leaf;
  f->op = (u8)op;
  f->nKey = (u8)nKey;
  f->nVal = (u16)nVal;
  if( nKey>0 ) memcpy(f->aKey, pKey, nKey);
}

static int bfRsOpCallback(void *pCtx, u32 leaf, u32 root,
                          const u8 *pKey, int nKey, int nVal, int op){
  BfCache *pBf = ((BfRsCtx*)pCtx)->pBf;
  Pager *pPager = ((BfRsCtx*)pCtx)->pPager;
  DbPage *pPg;
  int i;
  if( op==-2 ) return bfRsFitCheck((BfRsCtx*)pCtx);
  if( op<0 ){
    /* Another transaction wrote page `leaf`.  This commit is about to move to
    ** the head of the log (btreeFixUnlocked upgrades its snapshot) and may
    ** read pages there -- free-list trunks, pages it relocates.  Upstream
    ** drops its own stale copies from the pager cache (walLockForCommit), but
    ** readDbPage also serves a page from a BF full-page copy, which describes
    ** OUR snapshot: a leaf another transaction freed and reused as a free-list
    ** trunk was read back as the old leaf, and allocateBtreePage followed
    ** garbage to page 19,713 (bench/mt_oracle.c soak: SIGSEGV in
    ** btreeRelocateRange, "database disk image is malformed").  Drop it now;
    ** the rebase after the commit rebuilds whatever the cache needs. */
    sqlite3BfFullPageDrop(pBf, leaf);
    sqlite3BfLeafBitClear(pBf, leaf);
    /* A page frame another transaction committed.  Upstream's page check
    ** must already have refused a commit that also WROTE this page (writing
    ** it means reading it); if we get here with it written, that check missed
    ** -- diagnose loudly in debug builds, refuse in all. */
    pPg = sqlite3PagerLookup(pPager, leaf);
    if( pPg ){
      int bWritten = sqlite3PagerIswriteable(pPg);
      sqlite3PagerUnref(pPg);
      if( bWritten ){
#ifdef SQLITE_DEBUG
        fprintf(stderr, "BF-CONC: page %u written by us AND by a later commit, "
                        "upstream page check did not refuse\n", leaf);
#endif
        return 1;
      }
    }
    return 0;
  }
  if( op==BFWAL_OP_CKPT ) return 0;    /* C4b: a checkpoint changes no row */
  if( op==BFWAL_OP_MERGED ){
    /* C3: another transaction merged keys [lo, hi] into base pages.  Its
    ** marker covers only ops up to its snapshot plus its own, so it cannot
    ** hide an op of ours or of a third transaction; but a merge inside a
    ** transaction can apply writes that never became ops (merged before its
    ** commit logged them -- the P1 gap C4 closes), e.g. deleting a row that
    ** existed only as a buffered insert, with no page frame at all.  So it
    ** conflicts with a read of any key in the range. */
    if( nKey!=16 ) return 1;
    return bfRsHitRange(pBf, root, bfDecodeRowid(pKey), bfDecodeRowid(pKey+8));
  }
  pBf->nConcOps++;
  /* C3: the C1 rules "an op on a leaf we wrote" and "an op on a leaf we
  ** merged" are gone.  Replay places every record by key (a split we made
  ** cannot strand it), and our MERGED marker does not cover ops committed after
  ** our snapshot (its snap/start).  Only the row matters now. */
  if( nKey!=8 ) return 1;              /* not a rowid key: be conservative */
  if( bfRsHit(pBf, root, bfDecodeRowid(pKey)) ) return 1;
  {
    /* Capacity: group the op with this transaction's records by the leaf
    ** that holds the key in our tree. */
    int rcNow = SQLITE_OK;   /* cached pages only: a failure means "not cached" */
    u32 leafNow = sqlite3BfLeafForKeyCached(((BfRsCtx*)pCtx)->pBt, root, pKey,
                                            &rcNow);
    if( leafNow==0 ) leafNow = leaf;     /* not cached: the writer's hint */
    if( bfRsOurUnlogged(pBf, leafNow) ){
      bfRsFitAdd((BfRsCtx*)pCtx, leafNow, pKey, nKey, nVal, op);
    }
  }
  (void)i;
  return 0;
}

/*
** C1 (2026-10-17): a BEGIN CONCURRENT commit may RENUMBER the pages it
** allocated at the end of the file (btreeFixUnlocked: another transaction
** committed the same page numbers), after validation and after its records
** were logged -- and BF keys records by leaf page number.  bench/mt_oracle.c,
** debug build: relocatePage met a mini-page on the page it was moving.  A
** record logged under the old number would replay onto the other
** transaction's page, and this cache would keep it keyed there.
**
** So the commit first merges every dirty mini-page of a page this transaction
** allocated (pgno >= iFirst, the file size at its snapshot + 1) into that page:
** the rows then move with the page image.  Done before validation, from
** sqlite3BtreeExclusiveLock, so whatever the merge writes is validated like
** any page write of the transaction.  (Until C3 their CLEARs were dropped,
** since a CLEAR was keyed by page number; MERGED markers are keyed by key.)
*/
typedef struct BfNewPgCtx BfNewPgCtx;
struct BfNewPgCtx { u32 iFirst; u32 *a; int n, nAlloc; int bOom; };
static int bfNewPgCallback(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfNewPgCtx *c = (BfNewPgCtx*)pCtx;
  if( pgno<c->iFirst || pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) return 0;
  if( !sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage) ) return 0;
  if( c->n>=c->nAlloc ){
    int nNew = c->nAlloc ? c->nAlloc*2 : 16;
    u32 *aNew = (u32*)sqlite3_realloc64(c->a, (u64)nNew*sizeof(u32));
    if( aNew==0 ){ c->bOom = 1; return 1; }
    c->a = aNew;
    c->nAlloc = nNew;
  }
  c->a[c->n++] = pgno;
  return 0;
}
int sqlite3BfBtreeFlushNewPages(Btree *p, u32 iFirst){
  BfCache *pBf;
  BfNewPgCtx c;
  int i, j;
  if( p==0 || p->pBt==0 || p->inTrans!=TRANS_WRITE ) return SQLITE_OK;
  pBf = btreeGetBfCache(p->pBt);
  if( pBf==0 ) return SQLITE_OK;
  memset(&c, 0, sizeof(c));
  c.iFirst = iFirst;
  sqlite3BfMapIterate(pBf, bfNewPgCallback, &c);
  if( c.bOom ){ sqlite3_free(c.a); return SQLITE_NOMEM_BKPT; }
  for(i=0; i<c.n; i++){
    BfMapEntry *pEntry = sqlite3BfMapLookup(pBf, c.a[i]);
    BfMiniPage *pMini;
    u64 nBal;
    Pgno root;
    if( pEntry==0 || pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) continue;
    pMini = (BfMiniPage*)pEntry->pPage;
    if( !sqlite3BfMiniPageIsDirty(pMini) || pMini->rootPgno<=1 ) continue;
    root = (Pgno)pMini->rootPgno;
    nBal = bfMisplacedBegin(pBf);
    if( bfFlushOneMiniPage(pBf, p, root, pMini)!=SQLITE_OK ) break;
    bfEscalateIfMisplaced(pBf, p, root, nBal);
  }
  sqlite3_free(c.a);
  /* C3: the MERGED markers of these merges are kept -- they are keyed by
  ** key range, not by the page numbers the commit is about to change. */
  (void)j;
  return SQLITE_OK;
}

/*
** Called with the WAL write lock held, after upstream's page validation passed
** (sqlite3BtreeExclusiveLock).  Tests every record op committed since our
** snapshot against the read set and, if none conflicts, ingests those frames
** into this connection's record index -- before our own frames are written,
** so the index has no gap -- and arms the cache rebase that CommitPhaseTwo
** runs.  Returns SQLITE_BUSY_SNAPSHOT on a conflict.
*/
int sqlite3BfBtreeConcurrentValidate(Btree *p){
  BfCache *pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  BfRsCtx ctx;
  int rc, bOther = 0;
  if( pBf==0 || !pBf->bRsActive ) return SQLITE_OK;
  pBf->nConcValidate++;
  memset(&ctx, 0, sizeof(ctx));
  ctx.pBf = pBf;
  ctx.pPager = p->pBt->pPager;
  ctx.pBt = p->pBt;
  {
    /* C3: this transaction's snapshot frame, the snap of its MERGED markers
    ** (the commit moves pWal->hdr to the head before it logs them). */
    u32 aSnap[3] = {0,0,0};
    sqlite3PagerBfSnapshot(p->pBt->pPager, aSnap);
    pBf->iConcSnap = aSnap[0];
    pBf->bConcSnap = 1;
  }
  rc = sqlite3PagerBfConcurrentScan(p->pBt->pPager, bfRsOpCallback, &ctx, &bOther);
  sqlite3_free(ctx.aFit);
  if( rc==SQLITE_BUSY_SNAPSHOT ) pBf->nConcConflict++;
  if( rc==SQLITE_OK && bOther ) pBf->bConcRebase = 1;
  return rc;
}

/*
** After a concurrent commit that other commits preceded: this connection's
** cache was built for the transaction's snapshot and holds its own records; the
** others' records are only in the log.  Bring the cache to the new snapshot by
** dropping and replaying exactly the leaves they touched (incremental
** invalidation; the touch list was extended by the commit scan and by our own
** frames).  Our own records are in the log too by now, so replaying a leaf we
** both touched loses nothing.  On any failure, forget the snapshot so the next
** transaction rebuilds the cache in full.
*/
void sqlite3BfBtreeConcurrentRebase(Btree *p){
  BfCache *pBf = sqlite3PagerGetBfCache(p->pBt->pPager);
  if( pBf==0 || !pBf->bConcRebase ) return;
  pBf->bConcRebase = 0;
  if( sqlite3BfBtreeSnapshotAdvance(p)!=SQLITE_OK ){
    pBf->bSnapSeen = 0;
  }
}
#endif /* SQLITE_BF_CONCURRENT */

#endif /* SQLITE_OMIT_BF_CACHE */
