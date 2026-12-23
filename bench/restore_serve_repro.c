/*
** A scan's cursor restored by the descent shortcut skipped rows (2026-12-22).
**
** A statement scans t; mid-scan the same connection writes t through another
** cursor, so the scan's position is saved and re-sought by rowid at the next
** step.  When the row it stood on was in the record cache, that re-seek was
** served without the leaf (BTCF_BfLeaf, the cursor parked on the PARENT page),
** and btreeNext/btreePrevious stepped from there: forwards the rest of the leaf
** was skipped, backwards the current row came twice.
**
** Build: cc -O1 -DSQLITE_BF_INSERT_BUFFERING -Ibuild restore_serve_repro.c build/sqlite3.c -lm
** Usage: restore_serve_repro DB      exit 0 OK, 1 BUG, 2 error/vacuous
*/
#include "sqlite3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define N 5000
static sqlite3 *db;
static void x(const char *z){
  char *e = 0;
  if( sqlite3_exec(db, z, 0, 0, &e) ){ printf("ERR %s: %s\n", z, e); exit(2); }
}
static void openDb(const char *z){
  if( sqlite3_open(z, &db) ) exit(2);
  x("PRAGMA bf_cache=ON; PRAGMA journal_mode=WAL; PRAGMA bf_promotion_rate=100;");
}
static int onStat(void *p, int n, char **a, char **c){
  (void)n; (void)c;
  if( strcmp(a[0], "seek_served")==0 ) *(int*)p = atoi(a[1]);
  return 0;
}
/* Scan, writing row iWrite when standing on iAt; every id once, in order? */
static int scan(const char *zDir, int bRev, int iAt, const char *zWrite){
  sqlite3_stmt *s;
  char z[100];
  int n = 0, bad = 0;
  sprintf(z, "SELECT id, v FROM t ORDER BY id%s", bRev ? " DESC" : "");
  if( sqlite3_prepare_v2(db, z, -1, &s, 0) ) exit(2);
  while( sqlite3_step(s)==SQLITE_ROW ){
    int id = sqlite3_column_int(s, 0);
    n++;
    if( id!=(bRev ? N+1-n : n) ) bad = 1;
    if( n>2*N ) break;                /* the reverse case never ended */
    if( id==iAt ) x(zWrite);
  }
  sqlite3_finalize(s);
  printf("%s: %d rows%s\n", zDir, n, bad || n!=N ? "  BUG" : "  OK");
  return bad || n!=N;
}
int main(int argc, char **argv){
  char z[1000];
  int bug = 0, nServed = 0;
  if( argc<2 ) return 2;
  remove(argv[1]);
  sprintf(z, "%s-wal", argv[1]); remove(z);
  sprintf(z, "%s-shm", argv[1]); remove(z);
  if( sqlite3_open(":memory:", &db) ) return 2;
  x("PRAGMA bf_cache=ON");
  sqlite3_close(db);
  openDb(argv[1]);
  x("CREATE TABLE t(id INTEGER PRIMARY KEY, v TEXT);"
    "WITH RECURSIVE c(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM c WHERE i<5000)"
    " INSERT INTO t SELECT i, printf('%050d', i) FROM c;");
  sqlite3_close(db);                       /* last close merges: plain pages */
  openDb(argv[1]);
  x("SELECT v FROM t WHERE id=2010; SELECT v FROM t WHERE id=2010;");
  sqlite3_exec(db, "PRAGMA bf_cache_stats", onStat, &nServed, 0);
  if( nServed==0 ){ printf("VACUOUS: row 2010 not cached\n"); return 2; }
  bug |= scan("forward", 0, 2010, "UPDATE t SET v='zz' WHERE id=4000");
  sqlite3_close(db);
  openDb(argv[1]);
  x("SELECT v FROM t WHERE id=2010; SELECT v FROM t WHERE id=2010;");
  bug |= scan("reverse", 1, 2010, "UPDATE t SET v='yy' WHERE id=100");
  sqlite3_close(db);
  return bug;
}
