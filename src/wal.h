/*
** 2010 February 1
**
** The author disclaims copyright to this source code.  In place of
** a legal notice, here is a blessing:
**
**    May you do good and not evil.
**    May you find forgiveness for yourself and forgive others.
**    May you share freely, never taking more than you give.
**
*************************************************************************
** This header file defines the interface to the write-ahead logging 
** system. Refer to the comments below and the header comment attached to 
** the implementation of each function in log.c for further details.
*/

#ifndef SQLITE_WAL_H
#define SQLITE_WAL_H

#include "sqliteInt.h"

/* Macros for extracting appropriate sync flags for either transaction
** commits (WAL_SYNC_FLAGS(X)) or for checkpoint ops (CKPT_SYNC_FLAGS(X)):
*/
#define WAL_SYNC_FLAGS(X)   ((X)&0x03)
#define CKPT_SYNC_FLAGS(X)  (((X)>>2)&0x03)

#ifdef SQLITE_OMIT_WAL
# define sqlite3WalOpen(x,y,z)                   0
# define sqlite3WalLimit(x,y)
# define sqlite3WalClose(v,w,x,y,z)              0
# define sqlite3WalBeginReadTransaction(y,z)     0
# define sqlite3WalEndReadTransaction(z)
# define sqlite3WalDbsize(y)                     0
# define sqlite3WalBeginWriteTransaction(y)      0
# define sqlite3WalEndWriteTransaction(x)        0
# define sqlite3WalUndo(w,x,y,z)                 0
# define sqlite3WalSavepoint(y,z)
# define sqlite3WalSavepointUndo(y,z)            0
# define sqlite3WalFrames(u,v,w,x,y,z)           0
# define sqlite3WalCheckpoint(q,r,s,t,u,v,w,x,y,z) 0
# define sqlite3WalCallback(z)                   0
# define sqlite3WalExclusiveMode(y,z)            0
# define sqlite3WalHeapMemory(z)                 0
# define sqlite3WalFramesize(z)                  0
# define sqlite3WalFindFrame(x,y,z)              0
# define sqlite3WalFile(x)                       0
# ifndef SQLITE_OMIT_BF_CACHE
#  define sqlite3WalBfStage(x,y,z)               0
#  define sqlite3WalBfStageClear(x)
#  define sqlite3WalBfIndex(x)                   0
#  define sqlite3WalBfFrameStats(w,x,y,z)
#  define sqlite3WalBfLogBytes(x)                0
#  define sqlite3WalBfNeedSeed(x)                0
#  define sqlite3WalBfSeedIndex(x)               0
#  define sqlite3WalBfSeedDone(x)
#  define sqlite3WalBfNoPersist(x)
#  define sqlite3WalBfArmGroupSync(x,y)
#  define sqlite3WalBfGroupWait(x)               0
#  define sqlite3WalBfCrossGen(x,y)              0
#  define sqlite3WalBfCrossGenDone(w,x,y,z)      0
#  define sqlite3WalBfSetLastSeg(w,x,y,z)
#  define sqlite3WalBfFramePages(v,w,x,y,z)      0
#  define sqlite3WalBfSyncPending(x)             0
#  define sqlite3WalBfWriteLockFirst(x)          0
#  define sqlite3WalBfWriteUnlockFirst(x)
#  define sqlite3WalBfGroupStats(x,y)
#  define sqlite3WalBfGeneration(w,x,y)          (*(y)=0)
#  define sqlite3WalBfHasStaged(x)               0
#  define sqlite3WalBfMxFrame(x)                 0
#  define sqlite3WalBfCkptLock(x)                SQLITE_OK
#  define sqlite3WalBfCkptUnlock(x)
#  define sqlite3WalBfLogCounts(x,y,z)
#  define sqlite3WalBfPrune(x)
#  define sqlite3WalBfPrunePending(x)            0
#  define sqlite3WalBfSetCkptCap(x)
#  define sqlite3WalBfHeadFrame(x)               0
#  define sqlite3WalBfStageTake(x,y,z)           (*(y)=0, *(z)=0)
# endif
# undef SQLITE_USE_SEH
#else

#define WAL_SAVEPOINT_NDATA 4

/* Connection to a write-ahead log (WAL) file. 
** There is one object of this type for each pager. 
*/
typedef struct Wal Wal;

/* Open and close a connection to a write-ahead log. */
int sqlite3WalOpen(sqlite3_vfs*, sqlite3_file*, const char *, int, i64, Wal**);
int sqlite3WalClose(Wal *pWal, sqlite3*, int sync_flags, int, u8 *);

/* Set the limiting size of a WAL file. */
void sqlite3WalLimit(Wal*, i64);

/* Used by readers to open (lock) and close (unlock) a snapshot.  A 
** snapshot is like a read-transaction.  It is the state of the database
** at an instant in time.  sqlite3WalOpenSnapshot gets a read lock and
** preserves the current state even if the other threads or processes
** write to or checkpoint the WAL.  sqlite3WalCloseSnapshot() closes the
** transaction and releases the lock.
*/
int sqlite3WalBeginReadTransaction(Wal *pWal, int *);
void sqlite3WalEndReadTransaction(Wal *pWal);

/* Read a page from the write-ahead log, if it is present. */
int sqlite3WalFindFrame(Wal *, Pgno, u32 *);
int sqlite3WalReadFrame(Wal *, u32, int, u8 *);

/* If the WAL is not empty, return the size of the database. */
Pgno sqlite3WalDbsize(Wal *pWal);

/* Obtain or release the WRITER lock. */
int sqlite3WalBeginWriteTransaction(Wal *pWal);
int sqlite3WalEndWriteTransaction(Wal *pWal);

/* Undo any frames written (but not committed) to the log */
int sqlite3WalUndo(Wal *pWal, int (*xUndo)(void *, Pgno), void *pUndoCtx, int);

/* Return an integer that records the current (uncommitted) write
** position in the WAL */
void sqlite3WalSavepoint(Wal *pWal, u32 *aWalData);

/* Move the write position of the WAL back to iFrame.  Called in
** response to a ROLLBACK TO command. */
int sqlite3WalSavepointUndo(Wal *pWal, u32 *aWalData);

/* Write a frame or frames to the log. */
int sqlite3WalFrames(Wal *pWal, int, PgHdr *, Pgno, int, int);
#ifndef SQLITE_OMIT_BF_CACHE
/* May a record-only commit carry its commit marker on the last record frame? */
int sqlite3WalBfCommitOnRecordOk(Wal *pWal, int sync_flags);
#endif

#ifndef SQLITE_OMIT_BF_CACHE
/* Stage a BF record-batch payload for the next commit; discard staged ones. */
int  sqlite3WalBfStage(Wal *pWal, const u8 *aData, int szPage);
void sqlite3WalBfStageClear(Wal *pWal);
/* The pgno->ops index rebuilt at recovery (NULL in steady state).  Opaque here;
** forward-declared so callers need not include bf_wal.h. */
typedef struct BfWalIndex BfWalIndex;
BfWalIndex *sqlite3WalBfIndex(Wal *pWal);
void sqlite3WalBfSetCkptCap(Wal *pWal);
u32 sqlite3WalBfHeadFrame(Wal *pWal);
struct BfKeyRef; struct BfKeyRange;
void sqlite3WalBfTouchedKeys(Wal*, struct BfKeyRef**, int*, struct BfKeyRange**, int*);
int sqlite3WalBfCatchUp(Wal *pWal);
int sqlite3WalBfBehind(Wal *pWal);
void sqlite3WalBfDbChanged(Wal *pWal);
int sqlite3WalBfReuseCover(Wal *pWal);
void sqlite3WalBfSnapshot(Wal *pWal, u32 *aOut);
int sqlite3WalBfTouched(Wal *pWal, const u32 *aOld, u32 **paPg, int *pnPg);
void sqlite3WalBfTouchReset(Wal *pWal);
#ifdef SQLITE_BF_CONCURRENT
int sqlite3WalBfConcurrentScan(Wal*, int(*)(void*,u32,u32,const u8*,int,int,int), void*, int*);
#endif
/* Write-amplification counters: record frames / page-image frames / commits. */
void sqlite3WalBfFrameStats(Wal *pWal, u64 *pnRec, u64 *pnPage, u64 *pnCommit);
u64 sqlite3WalBfLogBytes(Wal *pWal);
int sqlite3WalBfNeedSeed(Wal *pWal);
BfWalIndex *sqlite3WalBfSeedIndex(Wal *pWal);
void sqlite3WalBfSeedDone(Wal *pWal);
void sqlite3WalBfNoPersist(Wal *pWal);
void sqlite3WalBfArmGroupSync(Wal *pWal, int bOn);
int sqlite3WalBfGroupWait(Wal *pWal);
/* C4d */
#ifndef BF_CROSSINFO_TYPEDEF
#define BF_CROSSINFO_TYPEDEF
typedef struct BfCrossInfo BfCrossInfo;
#endif
int sqlite3WalBfCrossGen(Wal *pWal, BfCrossInfo *pX);
int sqlite3WalBfCrossGenDone(Wal *pWal, int bOk, const u32 *aSegSalt, u32 iSegMx);
void sqlite3WalBfSetLastSeg(Wal *pWal, int bKnown, const u32 *aSalt, u32 iMx);
int sqlite3WalBfFramePages(Wal *pWal, u32 iFrom, u32 iTo, u32 **paPg, int *pnPg);
int sqlite3WalBfSyncPending(Wal *pWal);
int sqlite3WalBfWriteLockFirst(Wal *pWal);
void sqlite3WalBfWriteUnlockFirst(Wal *pWal);
void sqlite3WalBfGroupStats(Wal *pWal, u64 *aOut);
void sqlite3WalBfGeneration(Wal *pWal, u32 *aSalt, u32 *pmxFrame);
/* True iff record payloads are staged for the pending commit. */
int sqlite3WalBfHasStaged(Wal *pWal);
/* Record-op ordering and rollback support (see wal.c). */
u32  sqlite3WalBfMxFrame(Wal *pWal);
int  sqlite3WalBfCkptLock(Wal *pWal);
void sqlite3WalBfCkptUnlock(Wal *pWal);
void sqlite3WalBfLogCounts(Wal *pWal, int *pnLog, int *pnCkpt);
void sqlite3WalBfPrune(Wal *pWal);
int  sqlite3WalBfPrunePending(Wal *pWal);
void sqlite3WalBfStageTake(Wal *pWal, u8 ***papStage, int *pnStage);
#endif

/* Copy pages from the log to the database file */ 
int sqlite3WalCheckpoint(
  Wal *pWal,                      /* Write-ahead log connection */
  sqlite3 *db,                    /* Check this handle's interrupt flag */
  int eMode,                      /* One of PASSIVE, FULL and RESTART */
  int (*xBusy)(void*),            /* Function to call when busy */
  void *pBusyArg,                 /* Context argument for xBusyHandler */
  int sync_flags,                 /* Flags to sync db file with (or 0) */
  int nBuf,                       /* Size of buffer nBuf */
  u8 *zBuf,                       /* Temporary buffer to use */
  int *pnLog,                     /* OUT: Number of frames in WAL */
  int *pnCkpt                     /* OUT: Number of backfilled frames in WAL */
);

/* Return the value to pass to a sqlite3_wal_hook callback, the
** number of frames in the WAL at the point of the last commit since
** sqlite3WalCallback() was called.  If no commits have occurred since
** the last call, then return 0.
*/
int sqlite3WalCallback(Wal *pWal);

/* Tell the wal layer that an EXCLUSIVE lock has been obtained (or released)
** by the pager layer on the database file.
*/
int sqlite3WalExclusiveMode(Wal *pWal, int op);

/* Return true if the argument is non-NULL and the WAL module is using
** heap-memory for the wal-index. Otherwise, if the argument is NULL or the
** WAL module is using shared-memory, return false. 
*/
int sqlite3WalHeapMemory(Wal *pWal);

#ifdef SQLITE_ENABLE_SNAPSHOT
int sqlite3WalSnapshotGet(Wal *pWal, sqlite3_snapshot **ppSnapshot);
void sqlite3WalSnapshotOpen(Wal *pWal, sqlite3_snapshot *pSnapshot);
int sqlite3WalSnapshotRecover(Wal *pWal);
int sqlite3WalSnapshotCheck(Wal *pWal, sqlite3_snapshot *pSnapshot);
void sqlite3WalSnapshotUnlock(Wal *pWal);
#endif

#ifndef SQLITE_OMIT_CONCURRENT
/* Tell the wal layer that we want to commit a concurrent transaction */
int sqlite3WalLockForCommit(Wal *pWal, PgHdr *pPg, Bitvec *pRead, Pgno*);

/* Upgrade the state of the client to take into account changes written
** by other connections */
int sqlite3WalUpgradeSnapshot(Wal *pWal);
#endif /* SQLITE_OMIT_CONCURRENT */

#ifdef SQLITE_ENABLE_ZIPVFS
/* If the WAL file is not empty, return the number of bytes of content
** stored in each frame (i.e. the db page-size when the WAL was created).
*/
int sqlite3WalFramesize(Wal *pWal);
#endif

/* Return the sqlite3_file object for the WAL file */
sqlite3_file *sqlite3WalFile(Wal *pWal);

#ifdef SQLITE_ENABLE_SETLK_TIMEOUT
int sqlite3WalWriteLock(Wal *pWal, int bLock);
void sqlite3WalDb(Wal *pWal, sqlite3 *db);
#endif

#ifdef SQLITE_USE_SEH
int sqlite3WalSystemErrno(Wal*);
#endif

#if defined(SQLITE_DEBUG) || defined(SQLITE_ENABLE_WALSTAT)
  void sqlite3WalStat(Wal*,sqlite3_str*);
#endif

/* sqlite3_wal_info() data */
int sqlite3WalInfo(Wal *pWal, u32 *pnPrior, u32 *pnFrame);

#endif /* ifndef SQLITE_OMIT_WAL */
#endif /* SQLITE_WAL_H */
