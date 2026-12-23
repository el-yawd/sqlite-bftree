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
** This file implements the main Bf-Tree cache module.
**
** The module has two distinct parts:
**
**   1. A sqlite3_pcache_methods2 implementation (bfCacheCreate/Fetch/Unpin/…)
**      that hands the pager FULL-size page buffers, i.e. a drop-in page cache.
**      This layer does NOT itself use mini-pages (bfCacheFetch leaves
**      pPage->pMiniPage == 0); it exists so btree.c/pager.c see the ordinary
**      fixed-page contract.
**
**   2. A record-level API (sqlite3BfRecordRead/Write, sqlite3BfCacheMerge*,
**      eviction) layered over the mapping table + the circular buffer of
**      variable-length mini-pages.  This is the actual Bf-Tree behaviour —
**      buffering writes and caching hot records at record granularity — and
**      it is driven from the btree.c hooks, not from the pcache path above.
**
** So mini-pages are an internal record-cache/write-buffer layer beside the
** fixed-page B-tree, not the buffers returned to the pager.  Keeping btree.c
** on fixed pages is a pragmatic adaptation (see BF_TREE_V2_PLAN.md "Future
** work — the faithful branch"), not a file-format compatibility requirement.
*/
#include "sqliteInt.h"
#include "bf_cache.h"
#include "bf_wal.h"    /* record-ops index replayed into the cache at recovery */

#ifndef SQLITE_OMIT_BF_CACHE

/* Context structure for the apply dirty record callback */
typedef struct BfApplyContext BfApplyContext;
struct BfApplyContext {
  Pager *pPager;     /* Pager instance */
  u32 pgno;          /* Page number */
};

/* Forward declaration for the callback function */
static int bfApplyDirtyRecordCallback(void *pCtx, const u8 *pKey, int nKey,
                                      const u8 *pVal, int nVal, u8 opType);

#ifdef SQLITE_BF_DEBUG
#include <fcntl.h>
#include <unistd.h>
static void bfAllocTrace(const char *zTag, const void *pPtr, int nSize){
  char zBuf[256];
  int n = snprintf(zBuf, sizeof(zBuf), "bfalloc: %s ptr=%p size=%d\n", zTag, pPtr, nSize);
  int fd = open("/home/yawd/Projects/tfg-stuff/sqlite/build/bf-allocs.log",
                O_WRONLY|O_CREAT|O_APPEND, 0644);
  if( fd>=0 ){ write(fd, zBuf, n); close(fd); }
}
#define BF_ALLOC_TRACE(t,p,n)  bfAllocTrace(t,p,n)
#else
#define BF_ALLOC_TRACE(t,p,n)  ((void)0)
#endif

/*
** Global state for the Bf-Tree cache module.
*/
static struct BfCacheGlobal {
  int isInit;                    /* True after initialization */
  sqlite3_mutex *mutex;          /* Global mutex */
  u64 nTotalAlloc;               /* Total bytes allocated */
  u64 nTotalPages;               /* Total pages in all caches */
} bfGlobal;

/*
** Page header structure for Bf-Tree pages.
** This embeds sqlite3_pcache_page as required by the interface.
*/
typedef struct BfPage BfPage;
struct BfPage {
  sqlite3_pcache_page page;      /* Base structure (pBuf, pExtra) */
  BfCache *pCache;               /* Owning cache */
  u32 pgno;                      /* Page number */
  u8 locType;                    /* Current location type */
  u8 flags;                      /* Page flags */
  u16 nRef;                      /* Reference count */
  BfMiniPage *pMiniPage;         /* Associated mini-page (if any) */
  BfPage *pNext;                 /* Hash chain */
  BfPage *pLruPrev, *pLruNext;   /* LRU list pointers */
};

/*
** Overrun guard (3.55, pcacheleak.test): 8 zero bytes between a page buffer
** and its extra space.  On a corrupt page the varint parser can read past
** the end of the buffer and return those bytes as a rowid.  pExtra begins
** with pcache.c's PgHdr, whose first member is a pointer, so without the
** guard a heap address leaked into query results.  stock pcache1 makes the
** same guarantee by starting PgHdr1 with high-bit-clear fields; here every
** byte is zero (never written: the pager writes only szPage bytes), so an
** overrunning varint ends on the first one.  8 keeps pExtra 8-byte aligned.
*/
#define BF_PAGE_OVERRUN  8

#define BF_PAGE_DIRTY    0x01
#define BF_PAGE_PINNED   0x02
#define BF_PAGE_RETAINED 0x04   /* unified pool: kept unpinned, off the LRU */

/*
** Extended BfCache structure with internal state.
*/
typedef struct BfCacheInt BfCacheInt;
struct BfCacheInt {
  BfCache base;                  /* Public structure */

  /* Hash table for page lookup */
  BfPage **apHash;               /* Hash table */
  int nHash;                     /* Hash table size */
  unsigned int iMaxKey;          /* Largest pgno currently in apHash */

  /* LRU list for unpinned pages */
  BfPage lru;                    /* LRU list anchor */
  int nRecyclable;               /* Pages on LRU list */

  /* Page pool */
  int nPage;                     /* Total pages in cache */
  int nPinned;                   /* Pinned pages */

  /* Configuration */
  int nMin;                      /* Minimum pages to keep */
  int nMax;                      /* Maximum pages */

  /* Unified pool (2026-10-05; the only design since 2026-10-06).  Retained pages --
  ** page 1 and interior pages -- live in the hash, unpinned, NOT on the LRU,
  ** and are excluded from nMax and xPagecount, as ../bf-tree keeps its inner
  ** nodes on the heap outside the buffer budget.  pFree recycles the BfPage
  ** structs of discarded leaves so a leaf read is not a malloc. */
  int nRetained;                 /* Pages carrying BF_PAGE_RETAINED */
  BfPage *pFree;                 /* Pool of discarded page structs */
  int nFree;                     /* Entries on pFree */
};
#define BF_PAGE_POOL_MAX 64

/*
** Forward declarations.
*/
static void bfCacheRemoveFromHash(BfCacheInt *pCache, BfPage *pPage, int freeFlag);
static BfPage *bfCachePinPage(BfPage *pPage);

/*
** Initialize the global Bf-Tree cache module.
*/
static int bfCacheInit(void *pArg){
  UNUSED_PARAMETER(pArg);

  if( bfGlobal.isInit ) return SQLITE_OK;

  memset(&bfGlobal, 0, sizeof(bfGlobal));

#if SQLITE_THREADSAFE
  bfGlobal.mutex = sqlite3MutexAlloc(SQLITE_MUTEX_STATIC_PMEM);
#endif

  bfGlobal.isInit = 1;
  BF_ALLOC_TRACE("cache-init", 0, 0);
  return SQLITE_OK;
}

/*
** Shutdown the global Bf-Tree cache module.
*/
static void bfCacheShutdown(void *pArg){
  UNUSED_PARAMETER(pArg);
  BF_ALLOC_TRACE("cache-shutdown", 0, 0);
  memset(&bfGlobal, 0, sizeof(bfGlobal));
}

/*
** Grow the page hash table to nNew buckets (a power of two).
**
** The bucket count MUST track the page count.  It used to be fixed at 256 for
** the life of the cache, which turned every xFetch into a linear walk of
** nMax/256 pages: at a 256 MiB page cache (65536 pages) that is a 256-entry
** chain per lookup, and measures as a ~13x slowdown against pcache1 on a
** read-only workload.  pcache1 keeps roughly one bucket per page for the same
** reason; bfCacheFetch now calls this whenever nPage reaches nHash.
*/
#define BF_MAX_HASH (1<<22)          /* 4M buckets; far above any real nMax */

static int bfCacheResizeHash(BfCacheInt *pCache, int nNew){
  BfPage **apNew;
  int i;
  BfPage *pPage, *pNext;

  assert( nNew>0 && (nNew & (nNew-1))==0 );
  if( nNew<=pCache->nHash ) return SQLITE_OK;
  apNew = (BfPage**)sqlite3MallocZero(sizeof(BfPage*) * (i64)nNew);
  if( !apNew ) return SQLITE_NOMEM;   /* keep the old table; still correct */

  /* Rehash existing entries */
  for(i = 0; i < pCache->nHash; i++){
    for(pPage = pCache->apHash[i]; pPage; pPage = pNext){
      pNext = pPage->pNext;
      int h = pPage->pgno % nNew;
      pPage->pNext = apNew[h];
      apNew[h] = pPage;
    }
  }

  sqlite3_free(pCache->apHash);
  pCache->apHash = apNew;
  pCache->nHash = nNew;

  return SQLITE_OK;
}

/*
** Create a new Bf-Tree cache.
*/
static sqlite3_pcache *bfCacheCreate(int szPage, int szExtra, int bPurgeable){
  BfCacheInt *pCache;
  i64 sz;
  int rc;

  assert( (szPage & (szPage - 1)) == 0 && szPage >= 512 && szPage <= 65536 );
  assert( szExtra < 300 );

  sz = sizeof(BfCacheInt);
  pCache = (BfCacheInt*)sqlite3MallocZero(sz);
  if( !pCache ) return 0;
  BF_ALLOC_TRACE("cache-create", pCache, (int)sz);

  /* Initialize base structure */
  pCache->base.szPage = szPage;
  pCache->base.szExtra = szExtra;
  pCache->base.bPurgeable = bPurgeable;

#if SQLITE_THREADSAFE
  /* A3a: the record-cache lock.  Recursive because the public entry points
  ** nest (sqlite3BfRecordRead -> sqlite3BfMapLookup). */
  pCache->base.mutex = sqlite3_mutex_alloc(SQLITE_MUTEX_RECURSIVE);
  if( pCache->base.mutex==0 ){
    BF_ALLOC_TRACE("cache-create-fail", pCache, (int)sz);
    sqlite3_free(pCache);
    return 0;
  }
#endif

  /* No circular buffer yet (2026-12-15): it is allocated when a pager
  ** attaches this cache as its record cache (sqlite3BfCacheEnsureRing, from
  ** sqlite3PagerOpenBfCache).  An in-memory database, the temp database and
  ** every ephemeral table get a page cache too, but never a record cache, so
  ** they no longer pay for an 8 MiB ring each (3.55's fossildelta.clitest
  ** and misc005.sql run under a 2 MB PRAGMA hard_heap_limit, and every
  ** INSERT ... RETURNING opens an ephemeral table). */
  rc = SQLITE_OK;

  /* Initialize mapping table */
  rc = sqlite3BfMapInit(&pCache->base);
  if( rc != SQLITE_OK ){
    BF_ALLOC_TRACE("cache-create-fail", pCache, (int)sz);
    sqlite3BfCircularBufferDestroy(&pCache->base.cb);
    sqlite3_mutex_free(pCache->base.mutex);
    sqlite3_free(pCache);
    return 0;
  }

  /* Size classes, ASCENDING.  The mini-page helpers scan this array forwards and
  ** take the first class that fits, so the order is not cosmetic: filled
  ** backwards, they returned 4096 every time.  Derived, and shared with the
  ** free list's copy -- if the two disagreed, a block allocated from one class
  ** would be freed into another. */
  sqlite3BfInitSizeClasses(pCache->base.aSizeClass,
                           (u32)sqlite3BfCacheMinRecord());

  /* Initialize hash table */
  rc = bfCacheResizeHash(pCache, 256);
  if( rc != SQLITE_OK ){
    BF_ALLOC_TRACE("cache-create-fail", pCache, (int)sz);
    sqlite3BfCircularBufferDestroy(&pCache->base.cb);
    sqlite3BfMapDestroy(&pCache->base);
    sqlite3_mutex_free(pCache->base.mutex);   /* leaked here (triggerA-3) */
    sqlite3_free(pCache);
    return 0;
  }

  /* Initialize LRU list anchor */
  pCache->lru.pLruPrev = &pCache->lru;
  pCache->lru.pLruNext = &pCache->lru;

  /* Set defaults */
  pCache->nMin = bPurgeable ? 10 : 0;
  pCache->nMax = 100;  /* Will be overridden by xCachesize */

  return (sqlite3_pcache*)pCache;
}

/*
** Set the cache size.
*/
static void bfCacheCachesize(sqlite3_pcache *p, int nMax){
  BfCacheInt *pCache = (BfCacheInt*)p;
  pCache->nMax = nMax;
  pCache->base.nMaxPage = nMax;
}

/*
** Return the number of pages in the cache.
*/
static int bfCachePagecount(sqlite3_pcache *p){
  BfCacheInt *pCache = (BfCacheInt*)p;
  return pCache->nPage - pCache->nRetained;   /* retained: outside the budget */
}

/*
** Allocate a new page buffer.
*/
static BfPage *bfCacheAllocPage(BfCacheInt *pCache){
  BfPage *pPage;
  int szAlloc;

  if( pCache->pFree ){
    /* Unified pool: a struct a discarded leaf gave back.  Its buffer content
    ** is undefined by the pcache contract; the header is reset by the caller
    ** (bfCacheFetch Step 5's "Initialize the page"). */
    pPage = pCache->pFree;
    pCache->pFree = pPage->pNext;
    pCache->nFree--;
    pPage->pNext = 0;
    pPage->pMiniPage = 0;
    return pPage;
  }

  szAlloc = sizeof(BfPage) + pCache->base.szPage + BF_PAGE_OVERRUN
          + pCache->base.szExtra;
  pPage = (BfPage*)sqlite3Malloc(szAlloc);
  if( !pPage ){
    BF_ALLOC_TRACE("page-alloc-null", 0, (int)szAlloc);
    return 0;
  }

  /* Zero entire allocation so page buffer and extra space are initialized */
  memset(pPage, 0, (size_t)szAlloc);

  /* Set up page pointers */
  pPage->page.pBuf = (u8*)pPage + sizeof(BfPage);
  pPage->page.pExtra = (u8*)pPage->page.pBuf + pCache->base.szPage
                     + BF_PAGE_OVERRUN;
  pPage->pCache = &pCache->base;
  BF_ALLOC_TRACE("page-alloc", pPage, szAlloc);
  return pPage;
}

/*
** Free a page buffer.
*/
static void bfCacheFreePage(BfPage *pPage){
  BF_ALLOC_TRACE("page-free", pPage, pPage && pPage->pCache ? ((BfCache*)pPage->pCache)->szPage + BF_PAGE_OVERRUN + ((BfCache*)pPage->pCache)->szExtra + (int)sizeof(BfPage) : 0);
  if( pPage->pMiniPage ){
    /* Deallocate mini-page from circular buffer */
    sqlite3BfCircularBufferDealloc(&pPage->pCache->cb, pPage->pMiniPage);
    pPage->pMiniPage = 0;
  }
  sqlite3_free(pPage);
}

/*
** Add a page to the hash table.
*/
static void bfCacheAddToHash(BfCacheInt *pCache, BfPage *pPage){
  int h = pPage->pgno % pCache->nHash;
  pPage->pNext = pCache->apHash[h];
  pCache->apHash[h] = pPage;
  if( pPage->pgno > pCache->iMaxKey ) pCache->iMaxKey = pPage->pgno;
}

/*
** Remove a page from the hash table.
*/
static void bfCacheRemoveFromHash(BfCacheInt *pCache, BfPage *pPage, int freeFlag){
  int h = pPage->pgno % pCache->nHash;
  BfPage **pp;

  for(pp = &pCache->apHash[h]; *pp; pp = &(*pp)->pNext){
    if( *pp == pPage ){
      *pp = pPage->pNext;
      break;
    }
  }

  /* Remove from LRU if present */
  if( pPage->pLruNext ){
    pPage->pLruPrev->pLruNext = pPage->pLruNext;
    pPage->pLruNext->pLruPrev = pPage->pLruPrev;
    pPage->pLruNext = 0;
    pPage->pLruPrev = 0;
    pCache->nRecyclable--;
  }

  pCache->nPage--;
  if( pPage->flags & BF_PAGE_RETAINED ){
    pPage->flags &= ~BF_PAGE_RETAINED;
    pCache->nRetained--;
  }

  if( freeFlag ){
    if( pCache->nFree<BF_PAGE_POOL_MAX && pPage->pMiniPage==0 ){
      pPage->pNext = pCache->pFree;
      pCache->pFree = pPage;
      pCache->nFree++;
    }else{
      bfCacheFreePage(pPage);
    }
  }
}

/*
** Pin a page (remove from LRU list).
*/
static BfPage *bfCachePinPage(BfPage *pPage){
  if( pPage->flags & BF_PAGE_RETAINED ){
    BfCacheInt *pCache = (BfCacheInt*)pPage->pCache;
    pPage->flags &= ~BF_PAGE_RETAINED;   /* re-classified at its next unpin */
    pCache->nRetained--;
    pCache->nPinned++;
  }
  if( pPage->pLruNext ){
    pPage->pLruPrev->pLruNext = pPage->pLruNext;
    pPage->pLruNext->pLruPrev = pPage->pLruPrev;
    pPage->pLruNext = 0;
    pPage->pLruPrev = 0;

    BfCacheInt *pCache = (BfCacheInt*)pPage->pCache;
    pCache->nRecyclable--;
    pCache->nPinned++;
  }
  pPage->flags |= BF_PAGE_PINNED;
  return pPage;
}

/*
** Fetch a page from the cache.
*/
static sqlite3_pcache_page *bfCacheFetch(
  sqlite3_pcache *p,
  unsigned int iKey,
  int createFlag
){
  BfCacheInt *pCache = (BfCacheInt*)p;
  BfPage *pPage;
  int h;

  /* Step 1: Look for existing page in hash table */
  h = iKey % pCache->nHash;
  for(pPage = pCache->apHash[h]; pPage; pPage = pPage->pNext){
    if( pPage->pgno == iKey ){
      /* Found - pin it and return */
      pPage->nRef++;
      /* A page-cache hit, NOT a mini-page hit.  These used to share
      ** nMiniPageHit, which made PRAGMA bf_cache_stats report the pcache hit
      ** rate instead of the record-cache hit rate — a number that stayed flat
      ** across an 8x sweep of bf_cache_size because it never depended on it. */
      pPage->pCache->nPageFetchHit++;
      return (sqlite3_pcache_page*)bfCachePinPage(pPage);
    }
  }

  /* Step 2: Not found */
  if( !createFlag ){
    return 0;
  }

  /* Step 3: Check if we can create a new page */
  if( createFlag == 1 ){
    /* Soft create - fail if at capacity */
    if( pCache->nPage - pCache->nRetained >= pCache->nMax
     && pCache->nRecyclable == 0 ){
      return 0;
    }
  }

  /* Step 4: Try to recycle an unpinned page */
  if( pCache->nPage - pCache->nRetained >= pCache->nMax ){
    BfPage *pRecycle = pCache->lru.pLruPrev;
    if( pRecycle != &pCache->lru ){
      /* Remove from LRU and hash */
      bfCacheRemoveFromHash(pCache, pRecycle, 0);
      /* Reuse the page structure.  The buffer is NOT zeroed: the pcache
      ** contract leaves a fetched page's content undefined (the pager reads
      ** it, or zeroes it itself past end-of-file), and pcache1 does not zero
      ** either.  This memset cost 4 KiB of stores per page-cache miss -- 7%
      ** of point-read cycles on this box's E-cores (2026-09-30 profile). */
      pPage = pRecycle;
    }else{
      pPage = 0;
    }
  }

  /* Step 5: Allocate new page if needed.  With createFlag==1 a failure is
  ** expected and handled -- the pager spills and retries with createFlag==2
  ** -- so it is a benign malloc failure, exactly as in pcache1Fetch
  ** (backup_malloc, 2026-10-26). */
  if( !pPage ){
    if( createFlag==1 ) sqlite3BeginBenignMalloc();
    pPage = bfCacheAllocPage(pCache);
    if( createFlag==1 ) sqlite3EndBenignMalloc();
    if( !pPage ) return 0;
  }

  /* Initialize the page */
  pPage->pgno = iKey;
  pPage->nRef = 1;
  pPage->flags = BF_PAGE_PINNED;
  pPage->pLruNext = 0;
  pPage->pLruPrev = 0;

  /* Zero the first word of pExtra.  pcache.c stores a PgHdr there and uses
  ** PgHdr.pPage==0 (the first field) to detect that the header must be
  ** re-initialized (see pcacheFetchFinish).  A recycled page still carries
  ** the previous page's PgHdr — old pgno, old PGHDR_* flags — and handing
  ** it out without this reset corrupts the database under cache spill.
  ** pcache1 does the same (pcache1FetchStage2). */
  *(void **)pPage->page.pExtra = 0;

  /* Record-level mini-pages are owned by the mapping table (see
  ** sqlite3BfRecordWrite).  Do NOT allocate one per pcache page here: the
  ** pointer is never read back, so it only floods the circular buffer with
  ** unreachable 64B slots and leaves a dangling reference once the FIFO
  ** eviction sweep reclaims them. */
  pPage->pMiniPage = 0;
  pPage->locType = BF_LOC_BASE;

  /* Add to hash table */
  bfCacheAddToHash(pCache, pPage);
  pCache->nPage++;
  pCache->nPinned++;

  /* Keep the chain length near 1.  Doubling is amortised O(1) and a failed
  ** allocation simply leaves the smaller table in place. */
  if( pCache->nPage >= pCache->nHash && pCache->nHash < BF_MAX_HASH ){
    (void)bfCacheResizeHash(pCache, pCache->nHash * 2);
  }

  pPage->pCache->nPageFetchMiss++;

  return (sqlite3_pcache_page*)pPage;
}

/*
** Unpin a page (make it eligible for recycling).
*/
static void bfCacheUnpin(
  sqlite3_pcache *p,
  sqlite3_pcache_page *pPg,
  int reuseUnlikely
){
  BfCacheInt *pCache = (BfCacheInt*)p;
  BfPage *pPage = (BfPage*)pPg;

  assert( pPage->pCache == &pCache->base );
  assert( pPage->flags & BF_PAGE_PINNED );

  pPage->nRef--;
  pPage->flags &= ~BF_PAGE_PINNED;
  pCache->nPinned--;

  if( !reuseUnlikely ){
    /* Unified pool, as ../bf-tree -- the ONLY design (owner, 2026-10-06; the
    ** split design with a full page store beside the ring is gone, see
    ** BF_TREE_V2_PLAN.md and results/unified).  A table leaf is cached only in the ring
    ** (mini-page or full page); unreferenced, its page buffer is dropped like
    ** the reference's per-operation tmp_buffer (mini_page_op.rs:257), and the
    ** next read comes from a ring full page (readDbPage) or from disk.  Inner
    ** nodes live outside the ring budget, always resident (inner_node.rs:
    ** heap-allocated, never evicted): page 1 and interior pages are retained
    ** off the LRU.  The known-leaf bitmap is exact for non-root table leaves;
    ** a root leaf is never marked and stays on the LRU.  SQLite only unpins a
    ** CLEAN page, so dropping one is always safe. */
    u8 *a = (u8*)pPage->page.pBuf;
    u8 t = a[pPage->pgno==1 ? 100 : 0];
#if defined(SQLITE_BF_INSERT_BUFFERING)
    /* The known-leaf bitmap exists only in write-buffering builds; without
    ** it (bf_ro) leaves cannot be told apart and stay on the LRU. */
    if( sqlite3BfLeafBitTest(&pCache->base, pPage->pgno) ){
      pCache->base.nPoolLeafDiscard++;
#if !defined(SQLITE_BF_NO_FULL_PAGE)
      sqlite3BfFullPageCapture(&pCache->base, pPage->pgno, a);     /* M2a */
#endif
      bfCacheRemoveFromHash(pCache, pPage, 1);
      return;
    }
#endif
    if( pPage->pgno==1 || t==0x05 || t==0x02 ){
      pPage->flags |= BF_PAGE_RETAINED;
      pCache->nRetained++;
      return;
    }
  }
  if( reuseUnlikely || pCache->nPage - pCache->nRetained > pCache->nMax ){
    /* Remove immediately */
    bfCacheRemoveFromHash(pCache, pPage, 1);
  }else{
    /* Add to LRU list (front = most recently used) */
    pPage->pLruNext = pCache->lru.pLruNext;
    pPage->pLruPrev = &pCache->lru;
    pCache->lru.pLruNext->pLruPrev = pPage;
    pCache->lru.pLruNext = pPage;
    pCache->nRecyclable++;
  }
}

/*
** Change the page number for a page.
*/
static void bfCacheRekey(
  sqlite3_pcache *p,
  sqlite3_pcache_page *pPg,
  unsigned int iOld,
  unsigned int iNew
){
  BfCacheInt *pCache = (BfCacheInt*)p;
  BfPage *pPage = (BfPage*)pPg;
  int hOld, hNew;
  BfPage **pp;

  assert( pPage->pgno == iOld );

  /* Remove from old hash bucket */
  hOld = iOld % pCache->nHash;
  for(pp = &pCache->apHash[hOld]; *pp; pp = &(*pp)->pNext){
    if( *pp == pPage ){
      *pp = pPage->pNext;
      break;
    }
  }

  /* Add to new hash bucket */
  pPage->pgno = iNew;
  hNew = iNew % pCache->nHash;
  pPage->pNext = pCache->apHash[hNew];
  pCache->apHash[hNew] = pPage;
  if( iNew > pCache->iMaxKey ) pCache->iMaxKey = iNew;
}

/*
** Truncate the cache - remove all pages with pgno >= iLimit.
**
** pager_end_transaction() calls xTruncate on EVERY commit, so the cost of this
** function is paid once per transaction whether or not the database actually
** shrank.  Sweeping the whole hash table here was measured at 50% of all
** cycles on an insert workload, and it made throughput fall 24x as the page
** cache grew from 8 MiB to 128 MiB (36,153 -> 1,512 ops/s with the database on
** tmpfs, i.e. with I/O removed); stock does not have that shape.
**
** So do what pcache1TruncateUnsafe() does upstream, for the same reason:
**
**   - if iLimit is above every page we hold, there is nothing to remove;
**   - if we are only shaving the last few pages off the end, visit just the
**     buckets that can hold a pgno in [iLimit, iMaxKey] -- at most
**     (iMaxKey-iLimit+1) of them -- instead of all nHash;
**   - only when many pages are being dropped is the full sweep worth it.
**
** iMaxKey is maintained by bfCacheAddToHash()/bfCacheRekey() and is an upper
** bound, never an exact maximum: after a truncation it is lowered to
** iLimit-1, and it is not raised again until a page above it is cached.  An
** upper bound is all the range test needs, and being conservative here can
** only cost an unnecessary full sweep, never a missed page.
*/
/*
** D3b known-leaf bitmap (bf_cache.h, BfCache.aLeafBit).  Set grows the map and
** silently does nothing on OOM: a missing bit only costs a leaf read, so the
** allocation is benign (malloc.test's fault injection checks this).
*/
void sqlite3BfLeafBitSet(BfCache *pBf, u32 pgno){
  u32 iByte = pgno>>3;
  if( iByte>=pBf->nLeafBit ){
    u32 nNew = pBf->nLeafBit ? pBf->nLeafBit : 1024;
    u8 *aNew;
    while( nNew<=iByte ) nNew *= 2;
    sqlite3BeginBenignMalloc();
    aNew = (u8*)sqlite3_realloc64(pBf->aLeafBit, nNew);
    sqlite3EndBenignMalloc();
    if( aNew==0 ) return;
    memset(&aNew[pBf->nLeafBit], 0, nNew - pBf->nLeafBit);
    pBf->aLeafBit = aNew;
    pBf->nLeafBit = nNew;
  }
  pBf->aLeafBit[iByte] |= (u8)(1<<(pgno&7));
}
void sqlite3BfLeafBitClear(BfCache *pBf, u32 pgno){
  if( (pgno>>3)<pBf->nLeafBit ) pBf->aLeafBit[pgno>>3] &= (u8)~(1<<(pgno&7));
}
void sqlite3BfLeafBitClearFrom(BfCache *pBf, u32 pgno){
  u32 i;
  if( pBf->nLeafBit==0 ) return;
  if( pgno==0 ){ memset(pBf->aLeafBit, 0, pBf->nLeafBit); return; }
  for(i=pgno; (i&7)!=0 && (i>>3)<pBf->nLeafBit; i++) sqlite3BfLeafBitClear(pBf, i);
  if( (i>>3)<pBf->nLeafBit ){
    memset(&pBf->aLeafBit[i>>3], 0, pBf->nLeafBit - (i>>3));
  }
}
int sqlite3BfLeafBitTest(BfCache *pBf, u32 pgno){
  if( (pgno>>3)>=pBf->nLeafBit ) return 0;
  return (pBf->aLeafBit[pgno>>3]>>(pgno&7)) & 1;
}

static void bfCacheTruncate(sqlite3_pcache *p, unsigned int iLimit){
  BfCacheInt *pCache = (BfCacheInt*)p;
  BfPage *pPage, *pNext;
  unsigned int h, iStop;

  /* Pages at or above iLimit are leaving the snapshot this cache describes
  ** (a shrinking file, or a pager reset after another connection wrote):
  ** whatever they are next, nobody has seen it yet. */
  sqlite3BfLeafBitClearFrom(&pCache->base, iLimit);
#if !defined(SQLITE_BF_NO_FULL_PAGE)
  /* M2: full pages at or above iLimit describe a page this pager no longer
  ** has -- or, on a reset after another connection wrote, no longer trusts. */
  sqlite3BfFullPageDropFrom(&pCache->base, iLimit);
#endif
  if( pCache->nHash==0 ) return;
  if( iLimit > pCache->iMaxKey ) return;      /* nothing at or above iLimit */

  if( (unsigned int)(pCache->iMaxKey - iLimit) < (unsigned int)pCache->nHash ){
    h = iLimit % (unsigned int)pCache->nHash;
    iStop = pCache->iMaxKey % (unsigned int)pCache->nHash;
  }else{
    h = 0;
    iStop = (unsigned int)pCache->nHash - 1;
  }
  for(;;){
    for(pPage = pCache->apHash[h]; pPage; pPage = pNext){
      pNext = pPage->pNext;
      if( pPage->pgno >= iLimit ){
        bfCacheRemoveFromHash(pCache, pPage, 1);
      }
    }
    if( h==iStop ) break;
    h = (h + 1) % (unsigned int)pCache->nHash;
  }
  pCache->iMaxKey = iLimit ? iLimit - 1 : 0;
}

/*
** Destroy a cache.
*/
static void bfCacheDestroy(sqlite3_pcache *p){
  BfCacheInt *pCache = (BfCacheInt*)p;
  int i;
  BfPage *pPage, *pNext;

  /* Free all pages */
  for(i = 0; i < pCache->nHash; i++){
    for(pPage = pCache->apHash[i]; pPage; pPage = pNext){
      pNext = pPage->pNext;
      bfCacheFreePage(pPage);
    }
  }

  while( pCache->pFree ){
    pPage = pCache->pFree;
    pCache->pFree = pPage->pNext;
    sqlite3_free(pPage);
  }
  BF_ALLOC_TRACE("cache-destroy", pCache, 0);
  sqlite3_free(pCache->base.aDirtyPg);
  pCache->base.aDirtyPg = 0;
  pCache->base.nDirtyPg = 0;
  pCache->base.nDirtyPgAlloc = 0;
  sqlite3_free(pCache->base.aUnlogPg);
  pCache->base.aUnlogPg = 0;
  pCache->base.nUnlogPg = 0;
  pCache->base.nUnlogPgAlloc = 0;
  pCache->base.bUnlogOverflow = 0;
  sqlite3_free(pCache->base.aFlushed);
  pCache->base.aFlushed = 0;
  sqlite3_free(pCache->base.aTxnPg);     /* C2a */
  pCache->base.aTxnPg = 0;
  pCache->base.nTxnPg = pCache->base.nTxnPgAlloc = 0;
  pCache->base.bTxnTrack = 0;
  sqlite3_free(pCache->base.aRs);        /* C1 read set (was never freed) */
  pCache->base.aRs = 0;
  pCache->base.nRs = pCache->base.nRsAlloc = 0;
  sqlite3_free(pCache->base.aLeafBit);
  pCache->base.aLeafBit = 0;
  sqlite3_free(pCache->base.pSpareScratch);
  pCache->base.pSpareScratch = 0;
  pCache->base.nLeafBit = 0;
  pCache->base.nFlushed = 0;
  pCache->base.nFlushedAlloc = 0;
#if defined(SQLITE_BF_INSERT_BUFFERING)
  /* Release the group-commit batch.  Anything still in it is DIRTY in its
  ** mini-page, so the close-time flush has already materialised it to base. */
  sqlite3BfBtreeGroupFree(&pCache->base);
#endif
  sqlite3_free(pCache->apHash);
  sqlite3BfCircularBufferDestroy(&pCache->base.cb);
  sqlite3_mutex_free(pCache->base.mutex);
  pCache->base.mutex = 0;
  sqlite3BfMapDestroy(&pCache->base);
  sqlite3_free(pCache);
}

/*
** Shrink the cache by freeing unpinned pages.
*/
static void bfCacheShrink(sqlite3_pcache *p){
  BfCacheInt *pCache = (BfCacheInt*)p;
  BfPage *pPage;

  while( pCache->nRecyclable > 0 ){
    pPage = pCache->lru.pLruPrev;
    if( pPage == &pCache->lru ) break;
    bfCacheRemoveFromHash(pCache, pPage, 1);
  }
}

/* Unified pool gauge: page 1 + interior pages held outside the budget. */
int sqlite3BfCacheRetainedPages(BfCache *p){
  return p ? ((BfCacheInt*)p)->nRetained : 0;
}

/*
** Set up the pcache_methods2 interface for Bf-Tree cache.
*/
/* True iff the configured page cache is the BF cache, i.e. every pager's
** sqlite3_pcache object is a BfCache (sqlite3PagerOpenBfCache). */
int sqlite3BfCacheIsPcacheProvider(void){
  return sqlite3GlobalConfig.pcache2.xCreate==bfCacheCreate;
}

void sqlite3BfCacheSetMethods(void){
  static const sqlite3_pcache_methods2 bfMethods = {
    1,                     /* iVersion */
    0,                     /* pArg */
    bfCacheInit,           /* xInit */
    bfCacheShutdown,       /* xShutdown */
    bfCacheCreate,         /* xCreate */
    bfCacheCachesize,      /* xCachesize */
    bfCachePagecount,      /* xPagecount */
    bfCacheFetch,          /* xFetch */
    bfCacheUnpin,          /* xUnpin */
    bfCacheRekey,          /* xRekey */
    bfCacheTruncate,       /* xTruncate */
    bfCacheDestroy,        /* xDestroy */
    bfCacheShrink          /* xShrink */
  };
  sqlite3_config(SQLITE_CONFIG_PCACHE2, &bfMethods);
}

/*
** Public wrapper to create a BfCache (P0.3).
** Used for creating per-pager caches.
*/
/* Allocate the ring of a cache that is becoming a pager's record cache, if
** it has none yet (bfCacheCreate allocates none). */
int sqlite3BfCacheEnsureRing(BfCache *pBf){
  if( pBf==0 || pBf->cb.pBuffer!=0 ) return SQLITE_OK;
  return sqlite3BfCircularBufferInit(&pBf->cb, sqlite3BfCacheBufferSize());
}

BfCache *sqlite3BfCacheCreate(int szPage, int szExtra, int bPurgeable){
  return (BfCache*)bfCacheCreate(szPage, szExtra, bPurgeable);
}

/*
** Public wrapper to destroy a BfCache (P0.3).
** Used for cleaning up per-pager caches.
*/
void sqlite3BfCacheDestroy(BfCache *pCache){
  bfCacheDestroy((sqlite3_pcache*)pCache);
}

/*
** High-level cache operations for record-level access.
** These bypass full page operations when possible.
*/

/*
** Copy-on-access second chance (Stage B2; paper 4.1, Figure 14).
**
** The ring evicts in FIFO order, which retains what was promoted most recently
** rather than what is read most often.  Measured at steady state that costs
** 18-25 points of hit rate against the Zipf ideal for the number of records
** actually cached, in every configuration tried.
**
** The reference's answer is not an eviction policy but a REGION: the head-most
** cb_copy_on_access_ratio of the ring (default 10%, PRAGMA bf_copy_on_access
** here).  A page touched inside that region -- i.e. one the head is about to
** reach -- is copied to the tail, so it survives this lap and survives the next
** only if it is touched again.  At ratio 0 that is plain FIFO and at ratio 1 it
** is strict LRU (tree.rs / mini_page_op.rs:151, storage.rs:332).
**
** The copy uses BF_COPY_REFERENCED, the reference's discard_cold_cache
** (leaf_node.rs:1528): the page SHEDS its cold cache records as it relocates.
** That is what makes the move pay for itself, and it is what the earlier
** attempt at this (measured +1.2 pts hit / -3.6% ops, and reverted) was
** missing -- it relocated whole pages and so bought retention with capacity.
**
** DEVIATION, deliberate: we relocate CLEAN mini-pages only, where the
** reference also relocates on insert.  Two reasons, both ours rather than the
** paper's.  (1) evictCallback refuses a dirty mini-page outright, so a dirty
** page is already immune to the head and a second chance buys it nothing.
** (2) The forward merge scan walks a mini-page by INDEX across cursor steps
** (sqlite3BfBtreeMergeNextInsert), and only dirty pages carry the BFOP_INSERT
** records it is walking; shedding records under it would shift those indices.
** Relocating clean pages only keeps that invariant by construction.
*/
/*
** Allocation for a second-chance copy (2026-10-05).  The copy used to take
** whatever room the ring happened to have and skip when there was none.  Under
** M4's just-enough eviction the ring is always exactly full, and telemetry
** (coa_alloc_fails) showed 91-100% of copies skipped -- hot full pages then fell
** off the head, which is all of M4's measured read cost (results/m4).  So the
** copy evicts for its room like every other allocation, protecting the slab it
** copies FROM (evictCallback Case 0).  SQLITE_BF_COA_NO_EVICT restores the old
** take-what-is-free behaviour, for attribution.
*/
static void *bfAllocEvicting(BfCache*, u32);   /* M4, below */
static void *bfCoaAlloc(BfCache *pCache, void *pFrom, u32 size){
#if defined(SQLITE_BF_COA_NO_EVICT)
  UNUSED_PARAMETER(pFrom);
  return sqlite3BfCircularBufferAlloc(&pCache->cb, size);
#else
  void *pSave = pCache->pEvictProtect;
  void *p;
  pCache->pEvictProtect = pFrom;
  p = bfAllocEvicting(pCache, size);
  pCache->pEvictProtect = pSave;
  return p;
#endif
}

void sqlite3BfCacheCopyOnAccess(BfCache *pCache, BfMapEntry *pEntry){
#if !defined(SQLITE_BF_NO_COPY_ON_ACCESS)
  BfMiniPage *pMini, *pNew;
  void *pRaw;
  int nBefore, nAfter;

  if( !pCache || !pEntry ) return;
  if( pCache->cb.copyOnAccessRatio <= 0.0 ) return;
  if( pEntry->locType!=BF_LOC_MINI || !pEntry->pPage ) return;
  if( pCache->bBypassActive || pCache->bMergingActive ) return;

  pMini = (BfMiniPage*)pEntry->pPage;
  if( (void*)pMini == pCache->pEvictProtect ) return;
  /* Dirty pages get their second chance too (2026-10-06), as in ../bf-tree,
  ** whose move_cache_page_to_tail copies a mini-page whatever it holds
  ** (mini_page_op.rs:1047) -- the copy keeps every dirty record, since a
  ** dirty record is never cold (sqlite3BfKvIsColdCache).  It is also what
  ** keeps a hot dirty leaf away from the head, where it would stall the
  ** sweep (item 3).  SQLITE_BF_NO_DIRTY_COA restores clean-only. */
#if defined(SQLITE_BF_NO_DIRTY_COA)
  if( sqlite3BfMiniPageIsDirty(pMini) ) return;
#endif
  if( !sqlite3BfCircularBufferIsCopyOnAccess(&pCache->cb, pMini) ) return;

  pCache->nCoaAttempt++;
  pRaw = bfCoaAlloc(pCache, pMini, pMini->nodeSize);
  if( !pRaw ){             /* no room to move it: let the head have it */
    pCache->nCoaAllocFail++;
    return;
  }
  sqlite3BfCircularBufferMarkReady(pRaw);
  pNew = (BfMiniPage*)pRaw;

  nBefore = sqlite3BfMiniPageCount(pMini);
  if( sqlite3BfMiniPageCopy(pNew, pMini->nodeSize, pMini,
                            BF_COPY_REFERENCED)!=BF_OK ){
    sqlite3BfCircularBufferDealloc(&pCache->cb, pRaw);
    return;                /* leave the original exactly as it was */
  }
  nAfter = sqlite3BfMiniPageCount(pNew);

  /* The copy rebuilds the page flags from the records it carried; STALE is a
  ** property of the PAGE (its base image is out of date), not of any record. */
  pNew->flags |= (u16)(pMini->flags & BF_MINI_F_STALE);

  sqlite3BfCircularBufferDealloc(&pCache->cb, pMini);
  pEntry->pPage = pRaw;
  pCache->nCopyOnAccess++;
  pCache->nCopyOnAccessShed += (u64)(nBefore - nAfter);
#else
  UNUSED_PARAMETER(pCache);
  UNUSED_PARAMETER(pEntry);
#endif
}

/*
** M2 -- full pages (2026-10-02).
**
** ../bf-tree turns a leaf whose mini-page cannot grow any further into a FULL
** PAGE in the same ring: "we are already too large, we need to do whole page
** cache ... it caches the entire gap" (mini_page_op.rs:932-956, reached by
** read-promoted BFOP_CACHE records too, tree.rs:1419).  Scattered hot keys
** therefore stay records and clustered ones become pages, in ONE pool under one
** FIFO/second-chance policy.  Here the leaf IS a SQLite page, so a full page is
** an exact copy of the clean pcache page, and it is served at the pager: a
** pcache miss on that leaf (point read, scan or write) is filled by memcpy
** from the ring instead of a device read (readDbPage, pager.c).
**
** Coherence.  A copy is taken only from a page that is not writeable in the
** current transaction, i.e. equal to what this pager would read.  It is dropped
** whenever that stops being true: the first sqlite3PagerWrite of the page
** (pager_write; since M2a it is marked stale there instead, and refreshed when
** the page is next released clean), a page move, the page being freed (ForgetPage), a shrink or
** pager reset (bfCacheTruncate), and ClearCache.  A buffered record write leaves
** the base page alone and so leaves the copy valid.  The slab is never put on the free list --
** its size is not a size class -- so an unlinked copy is simply an orphan the
** FIFO sweep reclaims.
**
** SQLITE_BF_NO_FULL_PAGE compiles the whole mechanism out.
*/
#if !defined(SQLITE_BF_NO_FULL_PAGE)
static int bfFullPageCreate(BfCache*, u32, u32, const u8*, int);
/* Caching a clean image is optional: a failed allocation only means the leaf
** is read from the pager next time, so it is a benign malloc failure in
** SQLite's sense (cf. pcache1's benignMalloc). */
int sqlite3BfFullPageCreate(BfCache *pCache, u32 pgno, u32 root, const u8 *aData){
  int rc;
  sqlite3BeginBenignMalloc();
  rc = bfFullPageCreate(pCache, pgno, root, aData, 0);
  sqlite3EndBenignMalloc();
  return rc;
}
static int bfFullPageCreate(BfCache *pCache, u32 pgno, u32 root, const u8 *aData,
                            int bKeepDirty){
  BfMapEntry *pEntry;
  BfMiniPage *pFull;
  void *pRaw;
  u32 size;

  if( !pCache || pgno<=1 || !aData || pCache->szPage<=0 ) return BF_ERROR;
  if( pCache->bBypassActive || pCache->bMergingActive ) return BF_ERROR;
  size = (u32)sizeof(BfMiniPage) + (u32)pCache->szPage;
  if( size>0xffff ) return BF_ERROR;     /* nodeSize is u16: 64 KiB pages */
  pEntry = sqlite3BfMapLookup(pCache, pgno);
  if( !bKeepDirty && pEntry && pEntry->locType==BF_LOC_MINI && pEntry->pPage
   && sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage) ){
    return BF_ERROR;            /* read-side promotion skips a leaf with writes */
  }
  if( pEntry && pEntry->pFull ){
    if( !pEntry->bFullStale ) return BF_OK;
    /* Refresh in place: the slab is this leaf's own and the right size. */
    pFull = (BfMiniPage*)pEntry->pFull;
    memcpy(BF_FULL_PAGE_DATA(pFull), aData, (size_t)pCache->szPage);
    if( root>1 ) pFull->rootPgno = root;
    pEntry->bFullStale = 0;
    pCache->nFullRefresh++;
    return BF_OK;
  }

  pRaw = bfAllocEvicting(pCache, size);
  if( !pRaw ) return BF_FULL;
  pFull = (BfMiniPage*)pRaw;
  memset(pFull, 0, sizeof(BfMiniPage));
  pFull->nodeSize = (u16)size;
  pFull->flags = BF_MINI_F_FULL;
  pFull->baseDiskOffset = -1;
  pFull->ownerPgno = pgno;
  pFull->rootPgno = root;
  memcpy(BF_FULL_PAGE_DATA(pFull), aData, (size_t)pCache->szPage);
  sqlite3BfCircularBufferMarkReady(pRaw);

  /* Re-read the entry: the evict-and-retry above may have unlinked the clean
  ** mini-page this replaces, or created nothing yet. */
  pEntry = sqlite3BfMapGetOrCreate(pCache, pgno);
  if( !pEntry ) return SQLITE_NOMEM;     /* the slab is an orphan: reclaimed */
  if( pEntry->locType==BF_LOC_MINI && pEntry->pPage
   && !sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage)
   && pEntry->pPage!=pCache->pEvictProtect ){
    /* Clean records only duplicate the copy.  Buffered ones stay beside it. */
    sqlite3BfCircularBufferDealloc(&pCache->cb, pEntry->pPage);
    pEntry->locType = BF_LOC_NULL;
    pEntry->pPage = 0;
  }
  pEntry->pFull = pRaw;
  pEntry->bFullStale = 0;
  if( pgno>pCache->iMaxFullPgno ) pCache->iMaxFullPgno = pgno;
  pCache->nFullCreate++;
  return BF_OK;
}

/*
** M2a (2026-12-22) -- the reference's write_load_full_page.  When a mini-page
** is full and cannot grow, ../bf-tree merges it and then caches the WHOLE leaf,
** "because it seems that this page is very hot" (mini_page_op.rs:1001-1035).
** Merging alone made a leaf of clustered hot keys restart from an almost empty
** mini-page every ~16 updates and re-read the leaf for the rest.
**
** Here the merge has just made the base page writeable, so there is nothing to
** copy yet that the pager would read back.  sqlite3BfBtreeMergeFullLeaf marks
** the entry (bWantFull), and this routine runs when the pager releases the leaf
** CLEAN (bfCacheUnpin): the bytes in hand are then exactly what the next read
** would return, and the buffer is about to be dropped, so the copy costs a
** memcpy and no I/O.  The same call refreshes a copy a page write made stale.
**
** Unlike the reference, later writes are not applied INTO the full page: they
** are buffered in a new mini-page beside it, because the copy must stay equal
** to the base page for readDbPage to serve it.
**
** Ablation: SQLITE_BF_NO_WRITE_FULL_PAGE.
*/
void sqlite3BfFullPageCapture(BfCache *pCache, u32 pgno, const u8 *aData){
#if !defined(SQLITE_BF_NO_WRITE_FULL_PAGE)
  BfMapEntry *pEntry = sqlite3BfMapLookup(pCache, pgno);
  u32 root = 0, pgnoStall;
  int bWant;
  if( pEntry==0 || (pEntry->bWantFull==0 && pEntry->bFullStale==0) ) return;
  if( pCache->bBypassActive || pCache->bMergingActive || pCache->bNoCapture ){
    return;                              /* the flags stay: next release */
  }
  if( pEntry->locType==BF_LOC_MINI && pEntry->pPage ){
    root = ((BfMiniPage*)pEntry->pPage)->rootPgno;
  }
  bWant = pEntry->bWantFull && pEntry->pFull==0;
  pEntry->bWantFull = 0;                 /* one try per merge */
  /* A stall this optional sweep meets is not a write's to relieve. */
  pgnoStall = pCache->pgnoEvictStall;
  sqlite3BeginBenignMalloc();
  if( bfFullPageCreate(pCache, pgno, root, aData, 1)==BF_OK && bWant ){
    pCache->nFullWrite++;
  }
  sqlite3EndBenignMalloc();
  pCache->pgnoEvictStall = pgnoStall;
#else
  UNUSED_PARAMETER(pCache); UNUSED_PARAMETER(pgno); UNUSED_PARAMETER(aData);
#endif
}

/* Second chance for a full page, as sqlite3BfCacheCopyOnAccess gives a clean
** mini-page: a whole-slab copy (it has no records to shed).  The old slab is
** left as an orphan rather than freed -- see the coherence note above. */
static void bfFullCopyOnAccess(BfCache *pCache, BfMapEntry *pEntry){
#if !defined(SQLITE_BF_NO_COPY_ON_ACCESS)
  BfMiniPage *pOld = (BfMiniPage*)pEntry->pFull;
  void *pRaw;
  if( pCache->cb.copyOnAccessRatio <= 0.0 ) return;
  if( !sqlite3BfCircularBufferIsCopyOnAccess(&pCache->cb, pOld) ) return;
  pCache->nCoaAttempt++;
  pCache->nCoaFullAttempt++;
  pRaw = bfCoaAlloc(pCache, pOld, pOld->nodeSize);
  if( !pRaw ){
    pCache->nCoaAllocFail++;
    pCache->nCoaFullAllocFail++;
    return;
  }
  memcpy(pRaw, pOld, pOld->nodeSize);
  sqlite3BfCircularBufferMarkReady(pRaw);
  pEntry->pFull = pRaw;
  pCache->nCopyOnAccess++;
#else
  UNUSED_PARAMETER(pCache);
  UNUSED_PARAMETER(pEntry);
#endif
}

int sqlite3BfFullPageRead(BfCache *pCache, u32 pgno, void *pBuf, int szPage){
  BfMapEntry *pEntry;
  if( !pCache || pgno<=1 || pgno>pCache->iMaxFullPgno ) return 0;
  if( szPage!=pCache->szPage ) return 0;
  pEntry = sqlite3BfMapLookup(pCache, pgno);
  if( !pEntry || !pEntry->pFull || pEntry->bFullStale ) return 0;
  memcpy(pBuf, BF_FULL_PAGE_DATA(pEntry->pFull), (size_t)szPage);
  pCache->nFullRead++;
  bfFullCopyOnAccess(pCache, pEntry);
  return 1;
}

void sqlite3BfFullPageDrop(BfCache *pCache, u32 pgno){
  BfMapEntry *pEntry;
  if( !pCache || pgno<=1 || pgno>pCache->iMaxFullPgno ) return;
  pEntry = sqlite3BfMapLookup(pCache, pgno);
  if( pEntry && pEntry->pFull ){
    pEntry->pFull = 0;                 /* slab becomes an orphan */
    pEntry->bFullStale = 0;
    pCache->nFullDrop++;
  }
}

/* The page is about to be written (pager_write): stop serving the copy, but
** keep its slab for the refresh.  A drop here would leave one page-sized orphan
** in the ring per commit that touches the leaf. */
void sqlite3BfFullPageStale(BfCache *pCache, u32 pgno){
#if !defined(SQLITE_BF_NO_WRITE_FULL_PAGE)
  BfMapEntry *pEntry;
  if( pgno<=1 || pgno>pCache->iMaxFullPgno ) return;
  pEntry = sqlite3BfMapLookup(pCache, pgno);
  if( pEntry && pEntry->pFull ) pEntry->bFullStale = 1;
#else
  sqlite3BfFullPageDrop(pCache, pgno);
#endif
}

static int bfFullDropFromCb(void *pCtx, u32 pgno, BfMapEntry *pEntry){
  BfCache *pCache = (BfCache*)pCtx;
  if( pEntry->pFull && pgno>=pCache->iFullDropLimit ){
    pEntry->pFull = 0;
    pEntry->bFullStale = 0;
    pCache->nFullDrop++;
  }
  return 0;
}
/* Drop every full page at or above iLimit (bfCacheTruncate: a shrinking file,
** or a pager reset after another connection wrote). */
void sqlite3BfFullPageDropFrom(BfCache *pCache, u32 iLimit){
  if( pCache->iMaxFullPgno==0 || pCache->iMaxFullPgno<iLimit ) return;
  pCache->iFullDropLimit = iLimit;
  sqlite3BfMapIterate(pCache, bfFullDropFromCb, pCache);
  pCache->iMaxFullPgno = iLimit>0 ? iLimit-1 : 0;
}
#else
int sqlite3BfFullPageCreate(BfCache *p, u32 g, u32 r, const u8 *a){
  UNUSED_PARAMETER(p); UNUSED_PARAMETER(g); UNUSED_PARAMETER(r); UNUSED_PARAMETER(a);
  return BF_ERROR;
}
void sqlite3BfFullPageDrop(BfCache *p, u32 g){ UNUSED_PARAMETER(p); UNUSED_PARAMETER(g); }
#endif /* SQLITE_BF_NO_FULL_PAGE */

/*
** Read a record from the cache.
** First checks mini-page, then falls through to full page.
*/
int sqlite3BfRecordRead(BfCache *pCache, u32 pgno,
    const void *pKey, int nKey, void *pBuf, int *pnBuf){
  BfMapEntry *pEntry;

  pEntry = sqlite3BfMapLookup(pCache, pgno);
  if( !pEntry || pEntry->locType == BF_LOC_NULL ){
    return BF_NOT_FOUND;
  }

  if( pEntry->locType == BF_LOC_MINI && pEntry->pPage ){
    BfMiniPage *pMini = (BfMiniPage*)pEntry->pPage;
    int rc = sqlite3BfMiniPageSearch(pMini, pKey, nKey, pBuf, pnBuf);
    if( rc == BF_OK || rc == BF_DELETED ){
      pCache->nMiniPageHit++;
      /* Served: give the page its second chance if the head is close.  Safe
      ** here and nowhere else in this function -- pMini is dead after this
      ** point, the value has already been copied into the caller's buffer. */
      sqlite3BfCacheCopyOnAccess(pCache, pEntry);
      return rc;
    }
    /* Fall through to check base page */
  }

  pCache->nMiniPageMiss++;
  return BF_NOT_FOUND;  /* Caller should load from disk */
}

static int bfRecordWrite(BfCache*, u32, const void*, int, const void*, int, u8);
/*
** Write a record to the cache.
** Buffers in mini-page when possible.
**
** A clean record (BFOP_CACHE / BFOP_PHANTOM) is an optional copy of what the
** base already says; every caller absorbs its failure and the read falls back
** to the pager.  Its allocations are therefore benign in SQLite's sense.  A
** buffered mutation is NOT optional: its SQLITE_NOMEM reaches the statement.
*/
int sqlite3BfRecordWrite(BfCache *pCache, u32 pgno,
    const void *pKey, int nKey, const void *pVal, int nVal, u8 opType){
  int rc;
  if( opType==BFOP_CACHE || opType==BFOP_PHANTOM ){
    sqlite3BeginBenignMalloc();
    rc = bfRecordWrite(pCache, pgno, pKey, nKey, pVal, nVal, opType);
    sqlite3EndBenignMalloc();
  }else{
    rc = bfRecordWrite(pCache, pgno, pKey, nKey, pVal, nVal, opType);
  }
  return rc;
}
static int bfRecordWrite(BfCache *pCache, u32 pgno,
    const void *pKey, int nKey, const void *pVal, int nVal, u8 opType){
  BfMapEntry *pEntry;
  BfMiniPage *pMini;
  int rc;
  int wasDirty;
  int wasUnlogged;
  void *pNew;
  u32 newSize;

  pCache->nInsertGen++;     /* H2 probe memo: a key may become present */
  if( pCache->bTxnTrack && !pCache->bTxnOverflow
   && (pCache->nTxnPg==0 || pCache->aTxnPg[pCache->nTxnPg-1]!=pgno) ){
    /* C2a: remember the leaf for an incremental ROLLBACK. */
    if( pCache->nTxnPg>=pCache->nTxnPgAlloc ){
      int nNew = pCache->nTxnPgAlloc ? pCache->nTxnPgAlloc*2 : 64;
      u32 *aNew = 0;
      if( nNew<=BF_TXN_PG_MAX ){
        /* Benign: on failure bTxnOverflow sends ROLLBACK down the full
        ** rebuild, exactly as when the list outgrows BF_TXN_PG_MAX. */
        sqlite3BeginBenignMalloc();
        aNew = (u32*)sqlite3_realloc64(pCache->aTxnPg, (u64)nNew*sizeof(u32));
        sqlite3EndBenignMalloc();
      }
      if( aNew==0 ){
        pCache->bTxnOverflow = 1;
      }else{
        pCache->aTxnPg = aNew;
        pCache->nTxnPgAlloc = nNew;
      }
    }
    if( !pCache->bTxnOverflow ) pCache->aTxnPg[pCache->nTxnPg++] = pgno;
  }
  pEntry = sqlite3BfMapGetOrCreate(pCache, pgno);
  if( !pEntry ){
    BF_ALLOC_TRACE("map-getorcreate-nomem", pCache, (int)pgno);
    return SQLITE_NOMEM;
  }
  if( pEntry->pFull && !pEntry->bFullStale ){
    /* M2: the whole leaf is already cached; a clean record adds nothing.  A
    ** buffered mutation goes to a mini-page beside the copy, which stays the
    ** exact base image.
    **
    ** ... unless the mini-page beside it already answers for this key: reads
    ** ask it first, and a write path replaces the cached record BEFORE it
    ** writes the page (so before the copy goes stale).  Skipping that left the
    ** old row in front of the change (gen_write_full_stress seed 11). */
    if( opType==BFOP_CACHE || opType==BFOP_PHANTOM ){
      u8 opOld;
      if( pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0
       || !sqlite3BfMiniPageLookupOp((BfMiniPage*)pEntry->pPage, pKey, nKey,
                                     &opOld) ){
        return BF_OK;
      }
    }
#if defined(SQLITE_BF_NO_WRITE_FULL_PAGE)
    pEntry->pFull = 0;             /* pre-M2a: the copy or the mini-page */
    pCache->nFullDrop++;
#endif
  }

  /* A mini-page only a replay may have grown this large (bReplayGrow,
  ** 2026-10-17): a live buffered write must not add to it, or the bound the
  ** replay slack rests on -- every state a writer leaves fits the cap -- is
  ** gone, and the next replay can outgrow even the page size (mwriter_oracle
  ** seed 16, 8 writers).  Dirty: refuse, so the write merges this leaf first
  ** (merge-on-full).  Clean (merged since): drop it and start a fresh one. */
  if( pEntry->locType==BF_LOC_MINI && pEntry->pPage && !pCache->bReplayGrow
   && (opType==BFOP_INSERT || opType==BFOP_DELETE)
   && ((BfMiniPage*)pEntry->pPage)->nodeSize>BF_MAX_MINI_GROW ){
    if( sqlite3BfMiniPageIsDirty((BfMiniPage*)pEntry->pPage) ) return BF_FULL;
    sqlite3BfCircularBufferDealloc(&pCache->cb, pEntry->pPage);
    pEntry->locType = BF_LOC_NULL;
    pEntry->pPage = 0;
  }

  /* Get or create mini-page */
  if( pEntry->locType == BF_LOC_MINI && pEntry->pPage ){
    pMini = (BfMiniPage*)pEntry->pPage;
  }else{
    /* Allocate new mini-page */
    /* Ring full: reclaim clean/orphaned mini-pages from the FIFO head and
    ** retry (bfAllocEvicting, M4).  The sweep refuses dirty mini-pages
    ** (evictCallback), so buffered writes are never dropped; if the head is
    ** dirty the sweep aborts, the retry fails and the caller falls back to the
    ** base-page path.  Safe here: pEntry has no mini-page linked yet, so the
    ** sweep cannot reclaim anything this call still references. */
    pNew = bfAllocEvicting(pCache, pCache->aSizeClass[0]);
    if( !pNew ){
      BF_ALLOC_TRACE("cbuf-alloc-null", &pCache->cb, (int)pCache->aSizeClass[0]);
      return BF_FULL;
    }

    sqlite3BfMiniPageInit((BfMiniPage*)pNew, pCache->aSizeClass[0], 0);
    sqlite3BfCircularBufferMarkReady(pNew);

    pEntry->locType = BF_LOC_MINI;
    pEntry->pPage = pNew;
    pMini = (BfMiniPage*)pNew;
    /* Record the back-pointers so the eviction sweep can resolve ownership by
    ** a direct map lookup.  Today the map is keyed per table, so owner == root
    ** == pgno; Phase 1.3 will pass the table root separately once owner becomes
    ** the hot leaf.  The size-upgrade path (below) carries these forward via
    ** sqlite3BfMiniPageCopy, so they need only be set here at creation. */
    pMini->ownerPgno = pgno;
    pMini->rootPgno = pgno;
  }

  /* Try to insert into mini-page */
  wasDirty = (pMini->flags & BF_MINI_F_DIRTY)!=0;
  wasUnlogged = (pMini->flags & BF_MINI_F_UNLOGGED)!=0;
  rc = sqlite3BfMiniPageInsert(pMini, pKey, nKey, pVal, nVal, opType);

  if( rc == BF_OK ){
    pCache->nDirty++;
    if( !wasDirty && (pMini->flags & BF_MINI_F_DIRTY)!=0 ){
      sqlite3BfDirtyListAdd(pCache, pgno);   /* clean -> dirty transition */
    }
    if( !wasUnlogged && (pMini->flags & BF_MINI_F_UNLOGGED)!=0 ){
      sqlite3BfUnlogListAdd(pCache, pgno);   /* now has something to log */
    }
    /* A write is an access: second chance on the WRITE path too, as
    ** ../bf-tree does after every insert into a cached page (tree.rs:992-995).
    ** pMini is dead after this point. */
    sqlite3BfCacheCopyOnAccess(pCache, pEntry);
    return BF_OK;
  }

  /* Mini-page full - upgrade to the smallest size class that actually FITS
  ** this record alongside the live ones.  Stepping a single class up (the old
  ** behaviour) left every record larger than 96 bytes unbufferable, because
  ** one step from the 64-byte initial allocation reaches only 128. */
  newSize = sqlite3BfMiniPageSizeClassFor(pMini, nKey, nVal,
                                          pCache->aSizeClass,
                   pCache->bReplayGrow ? BF_MAX_MINI_PAGE : BF_MAX_MINI_GROW);
#if !defined(SQLITE_BF_NO_MINI_CAP)
  if( newSize==0 && pMini->nodeSize>=BF_MAX_MINI_GROW && !pCache->bReplayGrow ){
    pCache->nMiniCap++;
  }
#endif
#if !defined(SQLITE_BF_NO_FULL_PAGE)
  /* M2: the reference's trigger.  A clean mini-page that would need a slab as
  ** large as the page itself (or cannot grow at all) caches the whole leaf
  ** instead -- a page then holds every row of the leaf for the bytes the
  ** mini-page would spend on a fraction of them.  The caller holds the page
  ** (sqlite3BfBtreePromoteRecord) and makes the copy. */
  if( (opType==BFOP_CACHE || opType==BFOP_PHANTOM) && !wasDirty
   && pCache->szPage>0
   && (newSize==0 || newSize >= (u32)pCache->szPage) ){
    return BF_WANT_FULL;
  }
#endif
  if( newSize > 0 && newSize <= BF_MAX_MINI_PAGE ){
    pNew = sqlite3BfCircularBufferAlloc(&pCache->cb, newSize);
    if( !pNew ){
      /* Ring full: reclaim from the FIFO head and retry (M4: bfAllocEvicting
      ** loops in batches), exactly as the
      ** create-a-mini-page path above does.  Without this the upgrade simply
      ** fails and the record is not cached -- and because nothing else ever
      ** calls sqlite3BfCacheEvict, a full ring meant a leaf could never grow
      ** past the size it happened to reach, so the cache froze with whatever
      ** it had admitted early.  Measured at saturation (16 MiB ring, 4M rows,
      ** zipf 0.99): 46.4% hit rate where the ideal for that many cached records
      ** is 71.5%.  The sweep refuses dirty mini-pages, so buffered writes are
      ** never dropped. */
      pCache->pEvictProtect = pMini;
      pNew = bfAllocEvicting(pCache, newSize);
      pCache->pEvictProtect = 0;
    }
    if( pNew ){
      sqlite3BfCircularBufferMarkReady(pNew);
      /* Shed cold cache records as we grow, exactly as the reference does at
      ** this same point -- mini_page_op.rs:744 upgrades with
      ** copy_initialize_to(..., discard_cold_cache = true).
      **
      ** This call used to pass BF_COPY_ALL, and the reason given was sound at
      ** the time: "this mini-page may hold buffered dirty writes that have
      ** never been read back, so their REF bit is irrelevant; dropping them
      ** would silently lose committed data."  BF_COPY_REFERENCED then meant
      ** "keep records with the REF bit", which would indeed have dropped
      ** them.  It now means the reference's discard_cold_cache
      ** (sqlite3BfKvIsColdCache): a dirty record is never cold whatever its
      ** REF bit says, so the hazard that comment describes cannot occur.
      **
      ** This is the copy that MATTERS for capacity.  Upgrades outnumber
      ** copy-on-access relocations by orders of magnitude -- every mini-page
      ** that outgrows its size class comes through here -- so it is where the
      ** paper's shedding actually buys ring space back.
      **
      ** DEFAULT OFF, against the reference, pending the end-of-B campaign.
      ** Tripwire A/B (30k rows, 256 KiB ring, promotion 100, NOT quotable):
      ** shedding bought +13.6% cached_records and -11.5% B/record, and cost
      ** NINE POINTS of hit rate (28.8% -> 19.7%).  The records it drops were
      ** genuinely never read -- carrying the REF bit across the copy was built
      ** and measured and changed the numbers not at all -- they were simply
      ** read LATER, after the upgrade that shed them.  So "not read since it
      ** entered this page" is a poor coldness proxy whenever pages are copied
      ** often relative to the reuse distance, which is our situation and may
      ** not be the reference's.
      **
      ** A nine-point move is over the "stop" line for the tripwire tier, so
      ** this did not ship on by default on faith.
      **
      ** ON BY DEFAULT since 2026-10-06 (owner: "do exactly like the reference
      ** first, then experiment"); -DSQLITE_BF_NO_UPGRADE_SHED is the ablation.
      ** The tripwire above predates the unified pool and M2-M4. */
      rc = sqlite3BfMiniPageCopy((BfMiniPage*)pNew, newSize, pMini,
#if !defined(SQLITE_BF_NO_UPGRADE_SHED)
                                 BF_COPY_REFERENCED);
#else
                                 BF_COPY_ALL);
#endif
      if( rc==BF_OK ){
        int nShed = sqlite3BfMiniPageCount(pMini)
                      - sqlite3BfMiniPageCount((BfMiniPage*)pNew);
        if( nShed>0 ) pCache->nUpgradeShed += (u64)nShed;
      }
      if( rc != BF_OK ){
        sqlite3BfCircularBufferDealloc(&pCache->cb, pNew);
        if( rc == SQLITE_NOMEM ) return SQLITE_NOMEM;
        return rc;
      }

      sqlite3BfCircularBufferDealloc(&pCache->cb, pMini);

      /* Restore locType as well as pPage.  The evict-and-retry above can have
      ** unlinked this entry (locType = BF_LOC_NULL); re-pointing pPage alone
      ** then leaves a live mini-page that every read skips at its locType
      ** check.  pEvictProtect now stops that sweep, so this is belt and braces
      ** — but the two must be written together or the invariant is only true by
      ** accident. */
      pEntry->locType = BF_LOC_MINI;
      pEntry->pPage = pNew;
      pMini = (BfMiniPage*)pNew;
      pCache->nUpgrades++;

      rc = sqlite3BfMiniPageInsert(pMini, pKey, nKey, pVal, nVal, opType);
      if( rc == BF_OK ){
        pCache->nDirty++;
        if( !wasDirty && (pMini->flags & BF_MINI_F_DIRTY)!=0 ){
          sqlite3BfDirtyListAdd(pCache, pgno);
        }
        if( !wasUnlogged && (pMini->flags & BF_MINI_F_UNLOGGED)!=0 ){
          sqlite3BfUnlogListAdd(pCache, pgno);
        }
        return BF_OK;
      }
    }
  }

  /* Mini-page is at its max size class (or the ring refused a bigger block).
  ** Before giving up on a DIRTY record, reclaim the space held by this
  ** mini-page's pure-cache records: BFOP_CACHE duplicates a base cell and
  ** BFOP_PHANTOM marks a confirmed-absent key, so dropping either costs at most
  ** a later cache miss.  This matters a lot in practice — every insert's
  ** uniqueness probe leaves a PHANTOM behind, so without compaction a leaf's
  ** mini-page fills with clean junk and every subsequent buffered insert falls
  ** back to a base-page write (which then drags the whole table's dirty
  ** mini-pages to base with it). */
#if !defined(SQLITE_BF_NO_MINIPAGE_COMPACT)
  if( opType==BFOP_INSERT || opType==BFOP_DELETE ){
    u16 curSize = pMini->nodeSize;
    /* ... or when it has dead bytes (2026-10-17): a page of nothing but dirty
    ** records was refused here even when its LIVE records left room, because
    ** overwritten values are reclaimed only by a copy.  A replay has no merge
    ** to fall back to, so this is what makes sqlite3BfCacheLeafFits exact. */
    if( sqlite3BfMiniPageDirtyCount(pMini) < sqlite3BfMiniPageCount(pMini)
     || sqlite3BfMiniPageHasHoles(pMini) ){
      pNew = sqlite3BfCircularBufferAlloc(&pCache->cb, curSize);
      if( !pNew ){
        pCache->pEvictProtect = pMini;     /* same reclaim-and-retry */
        pNew = bfAllocEvicting(pCache, curSize);
        pCache->pEvictProtect = 0;
      }
      if( pNew ){
        sqlite3BfCircularBufferMarkReady(pNew);
        rc = sqlite3BfMiniPageCopy((BfMiniPage*)pNew, curSize, pMini,
                                   BF_COPY_DIRTY);
        if( rc==BF_OK ){
          sqlite3BfCircularBufferDealloc(&pCache->cb, pMini);
          pEntry->locType = BF_LOC_MINI;   /* see the upgrade path above */
          pEntry->pPage = pNew;
          pMini = (BfMiniPage*)pNew;
          pCache->nCompactions++;
          rc = sqlite3BfMiniPageInsert(pMini, pKey, nKey, pVal, nVal, opType);
          if( rc==BF_OK ){
            pCache->nDirty++;
            if( !wasDirty && (pMini->flags & BF_MINI_F_DIRTY)!=0 ){
              sqlite3BfDirtyListAdd(pCache, pgno);
            }
            if( !wasUnlogged && (pMini->flags & BF_MINI_F_UNLOGGED)!=0 ){
              sqlite3BfUnlogListAdd(pCache, pgno);
            }
            return BF_OK;
          }
        }else{
          /* Compaction failed: keep the original mini-page intact. */
          sqlite3BfCircularBufferDealloc(&pCache->cb, pNew);
          if( rc==SQLITE_NOMEM ) return SQLITE_NOMEM;
        }
      }
    }
  }
#endif /* !SQLITE_BF_NO_MINIPAGE_COMPACT */

  /* Still no room — caller must use the full base-page path for this record. */
  return BF_FULL;
}

/*
** Phase 2 (WAL) recovery: repopulate the record cache from the WAL's rebuilt
** pgno->ops index.  After a crash, walIndexRecover reconstructs pWalIdx by
** scanning the WAL's record frames; this replays those ops (in log order) back
** into the mini-page cache so the Phase-1 read hook surfaces them to queries —
** the WAL is the durable source that rehydrates the RAM cache.
**
** Records are written back as DIRTY (BFOP_INSERT/BFOP_DELETE): they are durable
** in the WAL but NOT yet in the base B-tree (checkpoint applies them lazily), so
** they must still be flushed to base at checkpoint/eviction.  They are left
** UNLOGGED (the logged flag stays clear): a subsequent commit will re-log them
** once — harmless because replay is idempotent and order-preserving — which is
** simpler than reconstructing the exactly-once marks across a crash.
**
** WAL format v2 persists both the target leaf and the owning table root.  The
** leaf remains the cache-map key; rootPgno is restored onto the mini-page so a
** checkpoint can open its replay cursor on the real table root even if no query
** has descended the table since recovery.  Treating the leaf as the root is not
** a harmless fallback: once replay splits that leaf, it creates a second tree
** beneath a child of the real root and leaves the B-tree structurally corrupt.
**
** Returns SQLITE_OK, or SQLITE_NOMEM if a write ran out of memory.
*/
typedef struct BfReplayCtx BfReplayCtx;
struct BfReplayCtx {
  BfCache    *pCache;
  BfWalIndex *pWalIdx;
  u32         mxFrame;      /* committed end of the log */
  int         bKeepBeyond;  /* replay ops past mxFrame too (rollback) */
  BfLeafFn    xLeaf;        /* where a key lives NOW (C3: placement by key) */
  void       *pLeafArg;
  u32        *aLeaf;        /* leaves written: shrunk at the end */
  int         nLeaf, nLeafAlloc;
  int         rc;           /* first error, sticky */
};

/*
** After a leaf's replay: a mini-page the replay grew past the M5 cap
** (bReplayGrow) goes back to the smallest class that holds its records, as
** long as that is within the cap -- which it is whenever the leaf's log ends
** in a state some writer had (every writer state fits the cap).  Otherwise
** every live write to the leaf would be refused and merge it (sqlite3BfRecordWrite).
*/
static void bfReplayShrink(BfCache *pCache, u32 pgno){
  BfMapEntry *pEntry = sqlite3BfMapLookup(pCache, pgno);
  BfMiniPage *pMini, *pNew;
  u32 used = (u32)sizeof(BfMiniPage), sz = 0;
  int i, k;
  if( pEntry==0 || pEntry->locType!=BF_LOC_MINI || pEntry->pPage==0 ) return;
  pMini = (BfMiniPage*)pEntry->pPage;
  if( pMini->nodeSize<=BF_MAX_MINI_GROW ) return;
  for(i=0; i<sqlite3BfMiniPageCount(pMini); i++){
    const u8 *pK; const u8 *pV; int nK, nV; u8 op;
    if( sqlite3BfMiniPageAt(pMini, i, &pK, &nK, &pV, &nV, &op) ){
      used += (u32)sizeof(BfKVMeta) + (u32)nK + (u32)nV;
    }
  }
  for(k=0; k<BF_SIZE_CLASS_COUNT; k++){
    if( pCache->aSizeClass[k]>BF_MAX_MINI_GROW ) break;
    if( pCache->aSizeClass[k]>=used ){ sz = pCache->aSizeClass[k]; break; }
  }
  if( sz==0 ) return;                 /* does not fit: live writes will merge */
  pCache->pEvictProtect = pMini;
  pNew = (BfMiniPage*)bfAllocEvicting(pCache, sz);
  pCache->pEvictProtect = 0;
  if( pNew==0 ) return;
  sqlite3BfCircularBufferMarkReady(pNew);
  if( sqlite3BfMiniPageCopy(pNew, (u16)sz, pMini, BF_COPY_ALL)!=BF_OK ){
    sqlite3BfCircularBufferDealloc(&pCache->cb, pNew);
    return;
  }
  pNew->flags |= (u16)(pMini->flags & BF_MINI_F_STALE);
  sqlite3BfCircularBufferDealloc(&pCache->cb, pMini);
  pEntry->locType = BF_LOC_MINI;
  pEntry->pPage = pNew;
}

/*
** C3 (2026-10-18): replay ONE key -- its last op unless a MERGED marker covers
** it (sqlite3BfWalIndexKeyState; every op is a full value, so earlier ops never
** matter, design P2) -- into the mini-page of the leaf that holds the key NOW
** (ctx->xLeaf, a descent), whatever leaf the writer used.  bRemove first
** retracts any record of the key already cached there (incremental replay:
** catch-up, rebase, rollback); a full rebuild starts from an empty cache.
**
** A record that will not fit even at the page-sized class (bReplayGrow) is a
** lost committed record: replay_dropped, which the callers turn into a full
** rebuild or an error, never a silent wrong answer.
*/
static void bfReplayKey(BfReplayCtx *ctx, u32 root, const u8 *pKey, int bRemove){
  BfCache *pCache = ctx->pCache;
  BfKeyState st;
  u32 leaf;
  int wr;
  u8 op;
  if( ctx->rc!=SQLITE_OK ) return;
  if( !sqlite3BfWalIndexKeyState(ctx->pWalIdx, root, pKey, ctx->mxFrame,
                                 ctx->bKeepBeyond, &st) && !bRemove ){
    return;
  }
  if( st.op<0 ){
    pCache->nReplaySuperseded++;
    if( !bRemove ) return;
  }
  if( ctx->xLeaf ){
    int rcLeaf = SQLITE_OK;
    leaf = ctx->xLeaf(ctx->pLeafArg, root, pKey, &rcLeaf);
    if( rcLeaf!=SQLITE_OK ){ ctx->rc = rcLeaf; return; }
  }else{
    leaf = st.hint;
  }
  if( leaf==0 ){
    if( st.op>=0 ) pCache->nReplayDropped++;   /* nowhere to put it */
    return;
  }
  if( bRemove ){
    BfMapEntry *pE = sqlite3BfMapLookup(pCache, leaf);
    if( pE && pE->locType==BF_LOC_MINI && pE->pPage ){
      sqlite3BfMiniPageRemove((BfMiniPage*)pE->pPage, pKey, 8);
    }
  }
  if( st.op<0 ) return;
  pCache->nReplayApplied++;
  op = (st.op==BFWAL_OP_DELETE) ? BFOP_DELETE : BFOP_INSERT;
  /* A replay may grow a mini-page past the M5 cap, up to the page size, and
  ** bfReplayShrink brings it back once the replay is done (2026-10-17). */
  pCache->bReplayGrow = 1;
  wr = sqlite3BfRecordWrite(pCache, leaf, pKey, 8, st.pVal, (int)st.nVal, op);
  /* Replay cannot fall back to a base write, so it must not give up while the
  ** ring can still yield space (gen_update_stress seed 11, 2026-10-03). */
  while( wr==BF_FULL && sqlite3BfCacheEvict(pCache, 64)>0 ){
    wr = sqlite3BfRecordWrite(pCache, leaf, pKey, 8, st.pVal, (int)st.nVal, op);
  }
  pCache->bReplayGrow = 0;
  if( wr==SQLITE_NOMEM ){ ctx->rc = SQLITE_NOMEM; return; }
  if( wr!=BF_OK ){ pCache->nReplayDropped++; return; }
  {
    BfMapEntry *pE = sqlite3BfMapLookup(pCache, leaf);
    if( pE && pE->locType==BF_LOC_MINI && pE->pPage ){
      ((BfMiniPage*)pE->pPage)->rootPgno = root;
    }
  }
  if( ctx->nLeaf==0 || ctx->aLeaf[ctx->nLeaf-1]!=leaf ){
    if( ctx->nLeaf>=ctx->nLeafAlloc ){
      int nNew = ctx->nLeafAlloc ? ctx->nLeafAlloc*2 : 64;
      u32 *aNew = (u32*)sqlite3_realloc64(ctx->aLeaf, (u64)nNew*sizeof(u32));
      if( aNew==0 ) return;               /* shrink is an optimisation */
      ctx->aLeaf = aNew;
      ctx->nLeafAlloc = nNew;
    }
    ctx->aLeaf[ctx->nLeaf++] = leaf;
  }
}
static int bfReplayKeyCallback(void *pCtx, u32 root, const u8 *pKey){
  BfReplayCtx *ctx = (BfReplayCtx*)pCtx;
  bfReplayKey(ctx, root, pKey, 0);
  return ctx->rc==SQLITE_OK ? BFWAL_OK : BFWAL_NOMEM;
}
static void bfReplayFinish(BfReplayCtx *ctx){
  int i;
  for(i=0; i<ctx->nLeaf; i++) bfReplayShrink(ctx->pCache, ctx->aLeaf[i]);
  sqlite3_free(ctx->aLeaf);
  ctx->aLeaf = 0;
  ctx->nLeaf = ctx->nLeafAlloc = 0;
}

/*
** Upper bound on the ring bytes a full replay needs (2026-10-12; key-centric
** since C3).  Per key with a live state: the record, twice (rounding up to a
** size class at most doubles a leaf's bytes), plus a mini-page header and the
** ring's per-allocation header as if every key were alone on its leaf.  Never
** under, often over: the cost is a larger ring for the rebuild.
*/
typedef struct BfBoundCtx BfBoundCtx;
struct BfBoundCtx {
  BfWalIndex *pWalIdx;
  u32         mxFrame;
  int         bKeepBeyond;
  u64         nBytes;
};
static int bfReplayBoundKey(void *pCtx, u32 root, const u8 *pKey){
  BfBoundCtx *ctx = (BfBoundCtx*)pCtx;
  BfKeyState st;
  sqlite3BfWalIndexKeyState(ctx->pWalIdx, root, pKey, ctx->mxFrame,
                            ctx->bKeepBeyond, &st);
  if( st.op>=0 ){
    ctx->nBytes += 2*((u64)sizeof(BfKVMeta) + 8 + st.nVal)
                 + 2*(u64)sizeof(BfMiniPage) + 16;
  }
  return BFWAL_OK;
}
u64 sqlite3BfCacheReplayBound(BfCache *pCache, BfWalIndex *pWalIdx,
    u32 mxFrame, int bKeepBeyond){
  BfBoundCtx ctx;
  if( pCache==0 || pWalIdx==0 ) return 0;
  ctx.pWalIdx = pWalIdx;
  ctx.mxFrame = mxFrame;
  ctx.bKeepBeyond = bKeepBeyond;
  ctx.nBytes = 0;
  sqlite3BfWalIndexForEachKey(pWalIdx, bfReplayBoundKey, &ctx);
  return ctx.nBytes;
}

/*
** C1 capacity check (2026-10-17), key-centric since C3: would leaf pgno's
** replay fit one mini-page at the M5 cap?  Replay writes each key once -- its
** final state -- so the bytes are the sum of final records, with no transient
** (the key-order vs mutation-order hazard of the leaf-keyed replay is gone).
** Conservative sum: every dirty record cached for the leaf (committed and this
** transaction's), plus every other commit's op on a key of the leaf (aExtra,
** placed by the caller), counting a key twice when both have it.
*/
int sqlite3BfCacheLeafFits(BfCache *pCache, u32 pgno, const BfFitOp *aExtra,
    int nExtra, BfMiniPage *pOurs){
  u64 total = sizeof(BfMiniPage);
  u32 cap = 0;
  int i, k;
  for(k=0; k<BF_SIZE_CLASS_COUNT; k++){
    u32 c = pCache->aSizeClass[k];
    if( c<=BF_MAX_MINI_GROW && c<=BF_MAX_MINI_PAGE && c>cap ) cap = c;
  }
  if( pOurs ){
    int n = sqlite3BfMiniPageCount(pOurs);
    for(i=0; i<n; i++){
      const u8 *pK; int nK, nV; u8 op;
      if( sqlite3BfMiniPageAt(pOurs, i, &pK, &nK, 0, &nV, &op)
       && (op==BFOP_INSERT || op==BFOP_DELETE) ){
        total += sizeof(BfKVMeta) + (u32)nK + (u32)nV;
      }
    }
  }
  for(i=0; i<nExtra; i++){
    if( aExtra[i].leaf!=pgno ) continue;
    total += sizeof(BfKVMeta) + aExtra[i].nKey
           + (aExtra[i].op==BFWAL_OP_DELETE ? 0 : aExtra[i].nVal);
  }
  return total<=cap;
}

/* Full replay into an empty cache. */
int sqlite3BfCacheReplayWal(BfCache *pCache, BfWalIndex *pWalIdx,
    u32 mxFrame, int bKeepBeyond, BfLeafFn xLeaf, void *pLeafArg){
  BfReplayCtx ctx;
  if( pCache==0 || pWalIdx==0 ) return SQLITE_OK;
  memset(&ctx, 0, sizeof(ctx));
  ctx.pCache  = pCache;
  ctx.pWalIdx = pWalIdx;
  ctx.mxFrame = mxFrame;
  ctx.bKeepBeyond = bKeepBeyond;
  ctx.xLeaf = xLeaf;
  ctx.pLeafArg = pLeafArg;
  ctx.rc      = SQLITE_OK;
  sqlite3BfWalIndexForEachKey(pWalIdx, bfReplayKeyCallback, &ctx);
  bfReplayFinish(&ctx);
  if( ctx.rc==SQLITE_OK ){
    /* Arm the pre-mutation / pre-scan / commit flush for the replayed rows. */
    pCache->bDirtyInserts = 1;
  }
  return ctx.rc;
}

/* Replay only the keys aKey[0..nKey) (incremental), each retracted first. */
int sqlite3BfCacheReplayKeys(BfCache *pCache, BfWalIndex *pWalIdx, u32 mxFrame,
    const BfKeyRef *aKey, int nKey, BfLeafFn xLeaf, void *pLeafArg){
  BfReplayCtx ctx;
  int i;
  if( pCache==0 ) return SQLITE_OK;
  memset(&ctx, 0, sizeof(ctx));
  ctx.pCache  = pCache;
  ctx.pWalIdx = pWalIdx;
  ctx.mxFrame = mxFrame;
  ctx.xLeaf = xLeaf;
  ctx.pLeafArg = pLeafArg;
  ctx.rc      = SQLITE_OK;
  for(i=0; i<nKey && ctx.rc==SQLITE_OK; i++){
    bfReplayKey(&ctx, aKey[i].root, aKey[i].aKey, 1);
  }
  if( ctx.rc==SQLITE_OK && ctx.nLeaf>0 ) pCache->bDirtyInserts = 1;
  bfReplayFinish(&ctx);
  return ctx.rc;
}

/*
** Callback function to apply dirty records to the base page during merge.
** This function is called for each record in the mini-page during merge.
**
** Parameters:
**   pCtx: BfApplyContext containing Pager and page number
**   pKey: Key bytes
**   nKey: Key length
**   pVal: Value bytes
**   nVal: Value length
**   opType: Operation type (BFOP_INSERT or BFOP_DELETE)
**
** Return: BF_OK on success, error code otherwise
*/
static int bfApplyDirtyRecordCallback(void *pCtx, const u8 *pKey, int nKey, 
                                      const u8 *pVal, int nVal, u8 opType){
  BfApplyContext *pApplyCtx = (BfApplyContext*)pCtx;
  Pager *pPager = pApplyCtx->pPager;
  u32 pgno = pApplyCtx->pgno;
  int rc;

  /* Only process dirty records (INSERT or DELETE operations) */
  if( opType == BFOP_INSERT ){
    /* Apply the insert to the base page */
    rc = sqlite3BfBtreeApplyInsert(pPager, pgno, pKey, nKey, pVal, nVal);
    if( rc != SQLITE_OK ){
      return rc;
    }
  }else if( opType == BFOP_DELETE ){
    /* Apply the delete to the base page */
    rc = sqlite3BfBtreeApplyDelete(pPager, pgno, pKey, nKey);
    if( rc != SQLITE_OK ){
      return rc;
    }
  }
  /* Other operation types (BFOP_CACHE, BFOP_PHANTOM) are not dirty records */
  
  return BF_OK;
}

/*
** Evict pages to free memory.
** Called by circular buffer when space is needed.
**
** Invoked for each allocation the FIFO sweep wants to reclaim.  Three cases:
**
**   1. Orphaned (no mapping entry references it): the mini-page was unlinked
**      by ClearCache after a rollback or superseded by a size upgrade.  Its
**      contents are unreachable, dirty or not — reclaim freely.
**
**   2. Mapped and clean: every record is BFOP_CACHE/BFOP_PHANTOM, i.e. pure
**      read-cache over data the base pages already hold.  Unlink the mapping
**      entry (so no dangling pointer survives the reclaim) and evict.
**
**   3. Mapped and dirty: holds buffered BFOP_INSERT/BFOP_DELETE records that
**      have NOT been applied to the base pages.  Eviction cannot apply them
**      here — the flush needs a Btree handle and a re-entrancy-safe call
**      point (see bfFlushOneMiniPage) — so REFUSE.  The sweep aborts and the
**      writer falls back to the base-page path; the buffered records stay
**      dirty and are applied by the next scan-prep or commit-time flush.
*/
static int evictCallback(void *pCtx, void *ptr){
  BfCache *pCache = (BfCache*)pCtx;
  BfMiniPage *pMini = (BfMiniPage*)ptr;
  BfMapEntry *pEntry;

  if( !pMini ) return BF_OK;

  /* Resolve ownership directly from the mini-page's back-pointer instead of a
  ** linear map scan (the map holds hundreds of entries once keyed per leaf).
  ** The entry may since have been re-pointed at a newer slab (size upgrade) or
  ** unlinked (ClearCache); only the entry that still points AT this exact slab
  ** owns it.  Any other outcome means the slab is orphaned. */
  /* Case 0: the slab a caller is mid-copy of.  sqlite3BfRecordWrite's upgrade
  ** and compaction paths set pEvictProtect before their evict-and-retry
  ** precisely so this sweep cannot take the page they are copying FROM — and
  ** until 2026-09-21 this function never looked at it, so the protection did
  ** nothing.  The consequence was silent data loss, not just a wasted copy: the
  ** sweep unlinks a CLEAN mini-page by setting locType = BF_LOC_NULL, the
  ** caller then re-points pEntry->pPage at its new slab WITHOUT restoring
  ** locType, and every later sqlite3BfRecordRead on that pgno returns
  ** BF_NOT_FOUND at its locType check — the record is present and invisible.
  **
  ** Reproduced by a cross-table differential against stock (12 tables, 256 KiB
  ** ring): exactly one INSERT lost, and sqlite3BfRecordRead returning
  ** BF_NOT_FOUND one instruction after sqlite3BfRecordWrite returned BF_OK for
  ** the same leaf and key.  It needs a CLEAN mini-page (a dirty one is refused
  ** below) that is being written into while the ring is full, which is why the
  ** single-table oracles never produced it. */
  if( (void*)pMini == pCache->pEvictProtect ) return BF_ERROR;

  pEntry = sqlite3BfMapLookup(pCache, pMini->ownerPgno);
  if( pEntry && pEntry->pFull==(void*)pMini ){
    pEntry->pFull = 0;               /* M2: a full page is always clean */
    pEntry->bFullStale = 0;
    pCache->nFullEvict++;
    return BF_OK;
  }
  if( pEntry == 0 || pEntry->locType != BF_LOC_MINI || pEntry->pPage != pMini ){
    return BF_OK;            /* Case 1: orphaned */
  }
  if( sqlite3BfMiniPageIsDirty(pMini) ){
    /* Case 3: dirty — refuse, never drop data.  Record WHICH leaf stalled the
    ** sweep so the btree layer can flush it and let the next sweep past; see
    ** sqlite3BfBtreeRelieveEvictStall().  Recording it here is free and cannot
    ** affect this call's outcome — we still refuse. */
    pCache->pgnoEvictStall = pMini->ownerPgno;
    pCache->nEvictStallSeen++;
    return BF_ERROR;
  }

  /* Case 2: clean — unlink, then allow the reclaim */
  pEntry->locType = BF_LOC_NULL;
  pEntry->pPage = 0;
  return BF_OK;
}


int sqlite3BfCacheEvict(BfCache *pCache, int nTarget){
  int nEvicted = 0;

  /* Scope pgnoEvictStall to THIS sweep (M1).  Leaving it set across calls made
  ** it sticky, and the counters showed the cost: a stall recorded by one sweep
  ** was consumed by a later, unrelated refusal -- a mini-page already at the
  ** maximum size class, which no flush can help -- so 52 flushes bought 4
  ** rescued inserts.  Cleared here, a non-zero stall afterwards means the sweep
  ** that just ran was genuinely blocked by a dirty slab. */
  pCache->pgnoEvictStall = 0;

  nEvicted = sqlite3BfCircularBufferEvictN(&pCache->cb, nTarget,
      evictCallback, pCache);

  pCache->nEvictBytes += nEvicted;
  return nEvicted;
}

/*
** M4 -- eviction batching (2026-10-05).  ../bf-tree evicts lazily and in small
** batches: an operation whose ring allocation fails calls
** evict_from_circular_buffer, which evicts entries one at a time until
** TARGET_EVICT_SIZE = 1024 bytes are reclaimed or 10 entries have gone
** (tree.rs:1008-1027), and then RETRIES THE OPERATION, looping until it fits
** (tree.rs:1097-1102, 1164-1170, 1214-1220).  This fork used to evict a fixed
** 16 entries -- 64 KiB when the head is full pages, 16 x 64 B when it is small
** orphans -- and retry once, then fall back (write-through, or the promotion
** dropped).
**
** bfAllocEvicting is that loop around one allocation.  It stops when the
** allocation fits, or when a batch reclaims nothing: the ring is empty, the
** head is dirty (evictCallback refuses), or it is pEvictProtect.  Batches never
** pass a refused slab, exactly as before.  PRAGMA bf_evict_target sets the byte
** target; 0 is the pre-M4 behaviour (one 16-entry sweep, one retry).
*/
static int bfEvictBatch(BfCache *pCache, int nTarget){
  int nBytes = 0, i;
  pCache->pgnoEvictStall = 0;          /* see sqlite3BfCacheEvict */
  for(i=0; i<BF_EVICT_BATCH_MAX_ENTRIES && nBytes<nTarget; i++){
    int n = sqlite3BfCircularBufferEvictOne(&pCache->cb, evictCallback, pCache);
    if( n<=0 ) break;
    nBytes += n;
  }
  pCache->nEvictBytes += nBytes;
  pCache->nEvictBatches++;
  return nBytes;
}

static void *bfAllocEvicting(BfCache *pCache, u32 size){
  void *p = sqlite3BfCircularBufferAlloc(&pCache->cb, size);
  int nTarget;
  if( p ) return p;
  nTarget = sqlite3BfCacheEvictTarget();
  if( nTarget<=0 ){
    sqlite3BfCacheEvict(pCache, BF_LEGACY_EVICT_ENTRIES);
    return sqlite3BfCircularBufferAlloc(&pCache->cb, size);
  }
  while( !p && bfEvictBatch(pCache, nTarget)>0 ){
    p = sqlite3BfCircularBufferAlloc(&pCache->cb, size);
  }
  if( !p ) pCache->nAllocFail++;
  return p;
}

/*
** Per-pager cache management (P0.3).
** Gets a BF-Tree cache for a specific pager (created via sqlite3PagerOpenBfCache).
** Implemented in pager.c where the Pager struct is fully defined.
*/

#endif /* !defined(SQLITE_OMIT_BF_CACHE) */
