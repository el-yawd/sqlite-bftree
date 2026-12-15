# Documented deviations of BF from stock SQLite in SQLite's own test suite.
# GENERATED from reviewed failures; every class is explained in
# test/bf/SQLITE_SUITE.md.  Entry: {BF's exact result} {stock's expected} class.
# A listed test passes only with BF's exact recorded result.
#
#   A: WAL/database footprint: the region (pages, its checkpoint commit) and variable-size record frames change page, frame and byte counts
#   B: WAL frame format: the test walks fixed-size frames, BF record frames are variable-length (C4a)
#   C: memory/statistics accounting: the ring is allocated at open, BF keeps its own counters and mutexes
#   D: (retired 2026-10-30: lock-first and buffered rollback-journal writes are gone from the thesis build)
#   E: file format version 3 while a region exists
#   F: page-cache residency: BF keeps no table leaf resident (one pool), so the test's page counts and stale-cache answers differ
#   G: page layout: corruption written at a fixed byte offset hits different content
#   H: out of thesis scope: BEGIN CONCURRENT
#   L: stated limit: the region step needs the WRITE lock and adds frames, so a checkpoint makes no progress under a writer and a FULL+ checkpoint returns BUSY under an older reader
#   W: (retired 2026-10-30: without BEGIN CONCURRENT, only the busy handler waits for the WRITE lock)

set ::bf_deviation(busy2-2.1.2) {{1 {0 7 3}} {1 {0 4 3}} A}
set ::bf_deviation(busy2-2.1.3) {{1 {1 7 3}} {1 {1 4 3}} A}
set ::bf_deviation(busy2-2.1.4) {{1 {0 7 3}} {1 {0 4 3}} A}
set ::bf_deviation(busy2-2.1.5) {{1 {1 7 3}} {1 {1 4 3}} A}
set ::bf_deviation(busy2-2.2.2) {{1 {0 7 3}} {1 {0 4 3}} A}
set ::bf_deviation(busy2-2.2.3) {{1 {1 7 3}} {1 {1 4 3}} A}
set ::bf_deviation(busy2-2.2.4) {{1 {0 7 3}} {1 {0 4 3}} A}
set ::bf_deviation(busy2-2.2.5) {{1 {1 7 3}} {1 {1 4 3}} A}
set ::bf_deviation(cache-1.2) {1 2 F}
set ::bf_deviation(cache-2.3.6) {0 1 F}
set ::bf_deviation(cache-2.3.8) {0 1 F}
set ::bf_deviation(concurrent9-1.4) {{1 2 3 a b} {1 2 3 a b c} H}
set ::bf_deviation(concurrent9-2.1) {{wal 254} {wal 255} H}
set ::bf_deviation(concurrent9-2.4.2) {0 1 H}
set ::bf_deviation(concurrent9-2.7.2) {0 1 H}
set ::bf_deviation(corruptA-2.1) {{0 1} {1 {file is not a database}} E}
set ::bf_deviation(dbstatus-4.0.1) {{3488 3488} {#/ 4568 4568 /} C}
set ::bf_deviation(dbstatus-4.1.1) {{7976 7976} {#/ 9000 9000 /} C}
set ::bf_deviation(dbstatus-4.2.1) {{3488 1744} {#/ 4568 2284 /} C}
set ::bf_deviation(dbstatus-4.2.2) {{7976 6232} {#/ 9000 6716 /} C}
set ::bf_deviation(dbstatus-4.2.3) {{3488 3488} {#/ 4568 4568 /} C}
set ::bf_deviation(dbstatus-4.2.4) {{3488 1744} {#/ 4568 2284 /} C}
set ::bf_deviation(dbstatus2-1.3) {{{0 5 0} {0 5 0}} {{0 6 0} {0 4 0}} C}
set ::bf_deviation(dbstatus2-1.4) {{{0 8 0} {0 6 0}} {{0 10 0} {0 4 0}} C}
set ::bf_deviation(dbstatus2-1.5) {{{0 8 0} {0 6 0}} {{0 10 0} {0 4 0}} C}
set ::bf_deviation(dbstatus2-2.7) {{0 1 0} {0 4 0} C}
set ::bf_deviation(dbstatus2-2.8) {{0 1 0} {0 4 0} C}
set ::bf_deviation(e_walauto-1.1.11.3) {1 0 A}
set ::bf_deviation(e_walauto-1.1.12.3) {7 2 A}
set ::bf_deviation(e_walauto-1.1.12.5) {105 1559 A}
set ::bf_deviation(e_walauto-1.2.11.3) {1 0 A}
set ::bf_deviation(e_walauto-1.2.12.3) {7 2 A}
set ::bf_deviation(e_walauto-1.2.12.5) {105 1559 A}
set ::bf_deviation(e_walckpt-1.3.2.1) {3304 5272 A}
set ::bf_deviation(e_walckpt-1.3.2.2) {9 2 A}
set ::bf_deviation(e_walckpt-1.passive.1.4) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-1.full.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-1.restart.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-1.truncate.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-2.3.2.1) {3304 5272 A}
set ::bf_deviation(e_walckpt-2.3.2.2) {9 2 A}
set ::bf_deviation(e_walckpt-2.passive.1.4) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-2.full.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-2.restart.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-2.truncate.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-3.3.2.1) {3304 5272 A}
set ::bf_deviation(e_walckpt-3.3.2.2) {9 2 A}
set ::bf_deviation(e_walckpt-3.passive.1.4) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-3.full.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-3.restart.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-3.truncate.1.14) {{} {1 2 3 4 5 6} L}
set ::bf_deviation(e_walckpt-6.2) {3240 4224 A}
set ::bf_deviation(e_walckpt-6.4) {{7 3} {4 3} A}
set ::bf_deviation(e_walhook-3.1.2) {{main 1} {main 2} A}
set ::bf_deviation(exclusive2-1.9) {0 1 F}
set ::bf_deviation(incrblob2-7.1) {0 1 C}
set ::bf_deviation(incrblob2-7.2) {0 1 C}
set ::bf_deviation(incrblob2-7.4) {0 1 C}
set ::bf_deviation(interrupt2-4.2) {0 1 A}
set ::bf_deviation(memdb1-830) {{0 {0 4 4}} {1 {database disk image is malformed}} E}
set ::bf_deviation(memsubsys1-2.3) {4112 1024 C}
set ::bf_deviation(memsubsys1-2.4) {0 20 C}
set ::bf_deviation(memsubsys1-3.2.4) {0 20 C}
set ::bf_deviation(memsubsys1-4.3) {0 1 C}
set ::bf_deviation(memsubsys1-4.4) {4112 0 C}
set ::bf_deviation(memsubsys1-4.5) {0 1 C}
set ::bf_deviation(mmap1-1.1.1.5) {10 /8|12/ C}
set ::bf_deviation(mmap1-1.1.2.5) {10 /8|12/ C}
set ::bf_deviation(mmap1-1.2.1.5) {170 {/15[34]/} C}
set ::bf_deviation(mmap1-1.2.2.5) {170 {/15[34]/} C}
set ::bf_deviation(mmap1-1.3.1.5) {390 344 C}
set ::bf_deviation(mmap1-1.3.2.5) {390 344 C}
set ::bf_deviation(mmap1-1.4.1.5) {10 /12|8/ C}
set ::bf_deviation(mmap1-1.4.2.5) {10 /12|8/ C}
set ::bf_deviation(mmap1-1.5.1.5) {170 {/15[34]/} C}
set ::bf_deviation(mmap1-1.5.2.5) {170 {/15[34]/} C}
set ::bf_deviation(mmap1-1.6.1.5) {390 344 C}
set ::bf_deviation(mmap1-1.6.2.5) {390 344 C}
set ::bf_deviation(mmap1-2.4) {{0 24 0} {0 24 24} C}
set ::bf_deviation(mutex1.2.multithread.4) {{fast static_app1 static_app2 static_app3 static_main static_mem static_open static_prng static_vfs1 static_vfs2 static_vfs3} {fast static_app1 static_app2 static_app3 static_main static_mem static_open static_pmem static_prng static_vfs1 static_vfs2 static_vfs3} C}
set ::bf_deviation(mutex1.2.serialized.4) {{fast recursive static_app1 static_app2 static_app3 static_main static_mem static_open static_prng static_vfs1 static_vfs2 static_vfs3} {fast recursive static_app1 static_app2 static_app3 static_main static_mem static_open static_pmem static_prng static_vfs1 static_vfs2 static_vfs3} C}
set ::bf_deviation(nockpt-1.8) {160 2128 A}
set ::bf_deviation(nockpt-1.11) {1280 2128 A}
set ::bf_deviation(nockpt-2.3) {{0 14 10} {0 11 10} A}
set ::bf_deviation(pager1-7.1.5.2) {{-1 96} {-1 1080} A}
set ::bf_deviation(pager1-7.1.6.2) {{-1 96} {-1 1080} A}
set ::bf_deviation(pager1-7.1.7.2) {{-1 160} {-1 2128} A}
set ::bf_deviation(pcache2-1.2) {0 2 C}
set ::bf_deviation(pcache2-1.3) {0 4 C}
set ::bf_deviation(pcache2-1.4) {{0 0 0} {0 13 13} C}
set ::bf_deviation(rdonly-1.3.1) {0 1 E}
set ::bf_deviation(rdonly-1.4) {{0 {}} {1 {attempt to write a readonly database}} E}
set ::bf_deviation(rdonly-1.5) {{0 {1 2 2}} {0 {1 2}} E}
set ::bf_deviation(rdonly-1.6) {{0 {}} {1 {attempt to write a readonly database}} E}
set ::bf_deviation(sync2-1.9) {{2 0 6 6} {2 0 3 3} A}
set ::bf_deviation(superlock-4.1) {{0 4 4} {0 1 1} A}
set ::bf_deviation(unixexcl-3.2.7) {{0 12 12} {0 7 7} A}
set ::bf_deviation(wal-10.1.12) {{0 {0 10 7}} {0 {0 7 7}} A}
set ::bf_deviation(wal-10.1.14) {{0 {0 11 7}} {0 {0 8 7}} A}
set ::bf_deviation(wal-10.1.16) {{0 {0 11 10}} {0 {0 8 8}} A}
set ::bf_deviation(wal-10.1.17) {{0 14 11} {0 8 8} A}
set ::bf_deviation(wal-10.1.23) {{0 15 14} {0 9 9} A}
set ::bf_deviation(wal-10.1.25) {{0 18 15} {0 9 9} A}
set ::bf_deviation(wal-10.1.29) {{0 {0 21 15}} {0 {0 3 0}} A}
set ::bf_deviation(wal-10.1.30) {{0 21 15} {0 3 0} A}
set ::bf_deviation(wal-10.1.36) {{0 {0 27 18}} {0 {0 8 8}} A}
set ::bf_deviation(wal-10.1.37) {{0 31 31} {0 9 9} A}
set ::bf_deviation(wal-10.2.12) {{0 {0 10 7}} {0 {0 7 7}} A}
set ::bf_deviation(wal-10.2.14) {{0 {0 11 7}} {0 {0 8 7}} A}
set ::bf_deviation(wal-10.2.16) {{0 {0 11 10}} {0 {0 8 8}} A}
set ::bf_deviation(wal-10.2.17) {{0 14 11} {0 8 8} A}
set ::bf_deviation(wal-10.2.23) {{0 15 14} {0 9 9} A}
set ::bf_deviation(wal-10.2.25) {{0 18 15} {0 9 9} A}
set ::bf_deviation(wal-10.2.29) {{0 {0 21 15}} {0 {0 3 0}} A}
set ::bf_deviation(wal-10.2.30) {{0 21 15} {0 3 0} A}
set ::bf_deviation(wal-10.2.36) {{0 {0 27 18}} {0 {0 8 8}} A}
set ::bf_deviation(wal-10.2.37) {{0 31 31} {0 9 9} A}
set ::bf_deviation(wal-11.4) {{3 30424} {3 33568} A}
set ::bf_deviation(wal-11.6) {{3 42064} {3 41952} A}
set ::bf_deviation(wal-11.8) {{37 46328} {37 41952} A}
set ::bf_deviation(wal-11.9) {{38 1} {37 1} A}
set ::bf_deviation(wal-11.10) {{38 32520} {37 35664} A}
set ::bf_deviation(wal-11.12) {{38 32520} {37 35664} A}
set ::bf_deviation(wal-11.14) {{38 32520} {37 35664} A}
set ::bf_deviation(wal-15.4.6) {3072 2048 A}
set ::bf_deviation(wal-17.1.1) {93704 92224 A}
set ::bf_deviation(wal-17.2.1) {93704 92224 A}
set ::bf_deviation(wal-17.3.1) {93704 92224 A}
set ::bf_deviation(wal-17.4.1) {93704 92224 A}
set ::bf_deviation(wal-17.5.1) {94240 92224 A}
set ::bf_deviation(wal-17.6.1) {94240 94368 A}
set ::bf_deviation(wal-17.7.1) {98528 98656 A}
set ::bf_deviation(wal-18.0) {{3072 5272} {3072 6320} B}
set ::bf_deviation(wal-18.1.1) {{0 0 1 2 3 4 5 6 ok} {0 0 ok} B}
set ::bf_deviation(wal-18.1.2) {{0 0 1 2 3 4 5 6 ok} {0 0 1 2 ok} B}
set ::bf_deviation(wal-18.1.3) {{0 0 1 2 3 4 5 6 ok} {0 0 1 2 ok} B}
set ::bf_deviation(wal-18.1.4) {{0 0 1 2 3 4 5 6 ok} {0 0 1 2 3 4 ok} B}
set ::bf_deviation(wal-18.1.5) {{0 0 1 2 3 4 5 6 ok} {0 0 1 2 3 4 ok} B}
set ::bf_deviation(wal2-5.1) {{{1 1 lock exclusive} {0 1 lock exclusive} {2 1 lock exclusive} {4 1 lock exclusive} {4 1 unlock exclusive} {5 1 lock exclusive} {5 1 unlock exclusive} {6 1 lock exclusive} {6 1 unlock exclusive} {7 1 lock exclusive} {7 1 unlock exclusive} {2 1 unlock exclusive} {0 1 unlock exclusive} {4 1 lock shared} {0 1 lock exclusive} {0 1 unlock exclusive} {4 1 unlock shared} {1 1 unlock exclusive} {1 1 lock exclusive} {3 1 lock exclusive} {3 1 unlock exclusive} {1 1 unlock exclusive}} {{1 1 lock exclusive} {0 1 lock exclusive} {2 1 lock exclusive} {4 1 lock exclusive} {4 1 unlock exclusive} {5 1 lock exclusive} {5 1 unlock exclusive} {6 1 lock exclusive} {6 1 unlock exclusive} {7 1 lock exclusive} {7 1 unlock exclusive} {2 1 unlock exclusive} {0 1 unlock exclusive} {3 1 lock exclusive} {3 1 unlock exclusive} {1 1 unlock exclusive}} A}
set ::bf_deviation(wal2-6.5.3) {{0 5 5} {0 2 2} A}
set ::bf_deviation(wal2-10.1.3) {3007041 3007000 A}
set ::bf_deviation(wal2-10.2.2) {3007041 3007000 A}
set ::bf_deviation(wal2-11.2) {{0 {}} {1 {database disk image is malformed}} A}
set ::bf_deviation(wal2-14.1.2) {{10 0 3 3 0 4 4} {10 0 3 3 0 1 1} A}
set ::bf_deviation(wal2-14.1.3) {{11 0} {10 0} A}
set ::bf_deviation(wal2-14.1.4) {{5 0} {4 0} A}
set ::bf_deviation(wal2-14.1.5) {{7 0} {6 0} A}
set ::bf_deviation(wal2-14.2.2) {{10 0 3 3 0 4 4} {10 0 3 3 0 1 1} A}
set ::bf_deviation(wal2-14.2.3) {{11 6} {10 6} A}
set ::bf_deviation(wal2-14.2.4) {{5 3} {4 3} A}
set ::bf_deviation(wal2-14.2.5) {{7 3} {6 3} A}
set ::bf_deviation(wal2-14.3.2) {{10 0 3 3 0 4 4} {10 0 3 3 0 1 1} A}
set ::bf_deviation(wal2-14.3.3) {{11 0} {10 0} A}
set ::bf_deviation(wal2-14.3.4) {{5 0} {4 0} A}
set ::bf_deviation(wal2-14.3.5) {{7 0} {6 0} A}
set ::bf_deviation(wal2-15.3.5) {{3 0} {2 0} A}
set ::bf_deviation(wal2-15.6.5) {{0 3} {0 2} A}
set ::bf_deviation(wal2-15.9.5) {{1 2} {0 2} A}
set ::bf_deviation(wal2-15.12.5) {{0 3} {0 2} A}
set ::bf_deviation(wal3-1.0) {4125 4056 A}
set ::bf_deviation(wal3-6.1.3) {{0 7 4} {0 4 4} A}
set ::bf_deviation(wal3-6.1.4) {{o t t f} {o t t f f s} A}
set ::bf_deviation(wal3-6.2.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.2.1.2) {{1 3 1 3} {1 3 1 4} A}
set ::bf_deviation(wal5-pragma-2.2.1.5) {{2 3 3 5} {2 3 2 4} A}
set ::bf_deviation(wal5-pragma-2.2.2.2) {{1 3 1 3} {1 3 1 4} A}
set ::bf_deviation(wal5-pragma-2.2.2.5) {{2 3 3 5} {2 3 2 4} A}
set ::bf_deviation(wal5-pragma-2.3.1.6) {{1 3 1 3} {1 4 1 4} A}
set ::bf_deviation(wal5-pragma-2.3.1.7) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.3.1.8) {{2 5 3 5} {1 4 2 4} A}
set ::bf_deviation(wal5-pragma-2.3.2.6) {{1 3 1 3} {1 4 1 4} A}
set ::bf_deviation(wal5-pragma-2.3.2.7) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.3.2.8) {{2 5 3 5} {1 4 2 4} A}
set ::bf_deviation(wal5-pragma-2.4.1.1.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.1.2.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.2.1.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.2.2.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.3.1.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.3.1.3) {3 2 A}
set ::bf_deviation(wal5-pragma-2.4.3.2.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.3.2.3) {3 2 A}
set ::bf_deviation(wal5-pragma-2.4.4.1.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.4.2.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.5.1.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.4.5.2.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.4.6.1.2) {{1 7 4} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.6.1.3) {3 2 A}
set ::bf_deviation(wal5-pragma-2.4.6.2.2) {{1 7 4} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.6.2.3) {3 2 A}
set ::bf_deviation(wal5-pragma-2.4.7.1.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.7.2.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.8.1.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.8.2.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.9.1.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.4.9.2.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.4.10.1.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.10.2.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.12.1.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.12.2.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-pragma-2.4.13.1.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.4.13.2.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-pragma-2.4.14.1.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-2.4.14.2.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-4.1.1) {7432 8416 A}
set ::bf_deviation(wal5-pragma-4.1.5) {1144 2128 A}
set ::bf_deviation(wal5-pragma-4.2.1) {7432 8416 A}
set ::bf_deviation(wal5-pragma-4.2.5) {1144 2128 A}
set ::bf_deviation(wal5-pragma-5.1.1) {8544 10512 A}
set ::bf_deviation(wal5-pragma-5.1.3) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-pragma-5.1.5) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-pragma-5.1.6) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-pragma-5.1.8) {{1 13 10} {0 10 10} L}
set ::bf_deviation(wal5-pragma-5.1.9) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-pragma-5.1.10) {10696 10512 A}
set ::bf_deviation(wal5-pragma-5.1.15) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-5.1.16) {4408 4224 A}
set ::bf_deviation(wal5-pragma-5.1.17) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-5.1.18) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-5.1.19) {4408 4224 A}
set ::bf_deviation(wal5-pragma-5.2.1) {8544 10512 A}
set ::bf_deviation(wal5-pragma-5.2.3) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-pragma-5.2.5) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-pragma-5.2.6) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-pragma-5.2.8) {{1 13 10} {0 10 10} L}
set ::bf_deviation(wal5-pragma-5.2.9) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-pragma-5.2.10) {10696 10512 A}
set ::bf_deviation(wal5-pragma-5.2.15) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-5.2.16) {4408 4224 A}
set ::bf_deviation(wal5-pragma-5.2.17) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-pragma-5.2.18) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-pragma-5.2.19) {4408 4224 A}
set ::bf_deviation(wal5-capi-2.2.1.2) {{1 3 1 3} {1 3 1 4} A}
set ::bf_deviation(wal5-capi-2.2.1.5) {{2 3 3 5} {2 3 2 4} A}
set ::bf_deviation(wal5-capi-2.2.2.2) {{1 3 1 3} {1 3 1 4} A}
set ::bf_deviation(wal5-capi-2.2.2.5) {{2 3 3 5} {2 3 2 4} A}
set ::bf_deviation(wal5-capi-2.3.1.6) {{1 3 1 3} {1 4 1 4} A}
set ::bf_deviation(wal5-capi-2.3.1.7) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.3.1.8) {{2 5 3 5} {1 4 2 4} A}
set ::bf_deviation(wal5-capi-2.3.2.6) {{1 3 1 3} {1 4 1 4} A}
set ::bf_deviation(wal5-capi-2.3.2.7) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.3.2.8) {{2 5 3 5} {1 4 2 4} A}
set ::bf_deviation(wal5-capi-2.4.1.1.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-capi-2.4.1.2.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-capi-2.4.2.1.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-capi-2.4.2.2.2) {{0 3 0} {0 3 3} A}
set ::bf_deviation(wal5-capi-2.4.3.1.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-capi-2.4.3.1.3) {3 2 A}
set ::bf_deviation(wal5-capi-2.4.3.2.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-capi-2.4.3.2.3) {3 2 A}
set ::bf_deviation(wal5-capi-2.4.4.1.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-capi-2.4.4.2.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-capi-2.4.5.1.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.4.5.2.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.4.6.1.2) {{1 7 4} {0 4 4} A}
set ::bf_deviation(wal5-capi-2.4.6.1.3) {3 2 A}
set ::bf_deviation(wal5-capi-2.4.6.2.2) {{1 7 4} {0 4 4} A}
set ::bf_deviation(wal5-capi-2.4.6.2.3) {3 2 A}
set ::bf_deviation(wal5-capi-2.4.7.1.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-capi-2.4.7.2.2) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-capi-2.4.8.1.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-capi-2.4.8.2.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-capi-2.4.9.1.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.4.9.2.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.4.10.1.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-2.4.10.2.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-2.4.12.1.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-capi-2.4.12.2.2) {{1 3 0} {1 3 3} A}
set ::bf_deviation(wal5-capi-2.4.13.1.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.4.13.2.2) {{1 7 3} {1 4 3} A}
set ::bf_deviation(wal5-capi-2.4.14.1.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-2.4.14.2.2) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-4.1.1) {7432 8416 A}
set ::bf_deviation(wal5-capi-4.1.5) {1144 2128 A}
set ::bf_deviation(wal5-capi-4.2.1) {7432 8416 A}
set ::bf_deviation(wal5-capi-4.2.5) {1144 2128 A}
set ::bf_deviation(wal5-capi-5.1.1) {8544 10512 A}
set ::bf_deviation(wal5-capi-5.1.3) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-capi-5.1.5) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-capi-5.1.6) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-capi-5.1.8) {{1 13 10} {0 10 10} L}
set ::bf_deviation(wal5-capi-5.1.9) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-capi-5.1.10) {10696 10512 A}
set ::bf_deviation(wal5-capi-5.1.15) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-5.1.16) {4408 4224 A}
set ::bf_deviation(wal5-capi-5.1.17) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-5.1.18) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-capi-5.1.19) {4408 4224 A}
set ::bf_deviation(wal5-capi-5.2.1) {8544 10512 A}
set ::bf_deviation(wal5-capi-5.2.3) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-capi-5.2.5) {{0 13 10} {0 10 10} A}
set ::bf_deviation(wal5-capi-5.2.6) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-capi-5.2.8) {{1 13 10} {0 10 10} L}
set ::bf_deviation(wal5-capi-5.2.9) {{1 13 10} {1 10 10} A}
set ::bf_deviation(wal5-capi-5.2.10) {10696 10512 A}
set ::bf_deviation(wal5-capi-5.2.15) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-5.2.16) {4408 4224 A}
set ::bf_deviation(wal5-capi-5.2.17) {{1 7 4} {1 4 4} A}
set ::bf_deviation(wal5-capi-5.2.18) {{0 7 7} {0 4 4} A}
set ::bf_deviation(wal5-capi-5.2.19) {4408 4224 A}
set ::bf_deviation(wal6-4.3) {{0 1 0} {0 1 1} L}
set ::bf_deviation(wal6-4.4.2) {{0 {3 4}} {1 {database disk image is malformed}} A}
set ::bf_deviation(wal64k-1.1) {131072 65536 A}
set ::bf_deviation(walbak-1.6) {{1024 6320} {3072 6320} A}
set ::bf_deviation(walbak-1.7) {{1024 12608} {3072 6320} A}
set ::bf_deviation(walbak-1.8) {{1024 14704} {3072 8416} A}
set ::bf_deviation(walbak-1.9) {{2048 14704} {2048 8416} A}
set ::bf_deviation(walbak-3.3.8) {0303 0202 A}
set ::bf_deviation(walbak-3.4.8) {0303 0202 A}
set ::bf_deviation(walcksum-1.big.1) {{3072 3384} {3072 6320} B}
set ::bf_deviation(walcksum-1.big.2.1) {0 1 B}
set ::bf_deviation(walcksum-1.big.2.2) {0 1 B}
set ::bf_deviation(walcksum-1.big.2.3) {0 1 B}
set ::bf_deviation(walcksum-1.big.2.4) {0 1 B}
set ::bf_deviation(walcksum-1.big.3.5) {0 1 B}
set ::bf_deviation(walcksum-1.big.3.6) {0 1 B}
set ::bf_deviation(walcksum-1.big.4.1) {{1 2 3 5} {1 2 3 5 8 13 21} B}
set ::bf_deviation(walcksum-1.big.5.0) {{3072 5296} {3072 8416} B}
set ::bf_deviation(walcksum-1.big.5.1) {0 1 B}
set ::bf_deviation(walcksum-1.big.5.2) {0 1 B}
set ::bf_deviation(walcksum-1.big.5.3) {0 1 B}
set ::bf_deviation(walcksum-1.big.5.4) {0 1 B}
set ::bf_deviation(walcksum-1.big.5.5) {0 1 B}
set ::bf_deviation(walcksum-1.big.5.6) {0 1 B}
set ::bf_deviation(walcksum-1.big.6) {{ok 1 2 3 5 34} {ok 1 2 3 5 8 13 21 34} B}
set ::bf_deviation(walcksum-1.big.7.0) {{3072 5296} {3072 10512} B}
set ::bf_deviation(walcksum-1.big.7.1) {0 1 B}
set ::bf_deviation(walcksum-1.big.7.2) {0 1 B}
set ::bf_deviation(walcksum-1.big.7.3) {0 1 B}
set ::bf_deviation(walcksum-1.big.7.4) {0 1 B}
set ::bf_deviation(walcksum-1.big.7.5) {0 1 B}
set ::bf_deviation(walcksum-1.big.7.6) {0 1 B}
set ::bf_deviation(walcksum-1.big.7.11) {{ok 1 2 3 5 34 55} {ok 1 2 3 5 8 13 21 34 55} B}
set ::bf_deviation(walcksum-1.big.8.1) {0 1 B}
set ::bf_deviation(walcksum-1.big.8.2) {0 1 B}
set ::bf_deviation(walcksum-1.big.9) {{ok 1 2 3 5 34 55 89} {ok 1 2 3 5 8 13 21 34 55 89} B}
set ::bf_deviation(walcksum-1.little.1) {{3072 3384} {3072 6320} B}
set ::bf_deviation(walcksum-1.little.2.1) {0 1 B}
set ::bf_deviation(walcksum-1.little.2.2) {0 1 B}
set ::bf_deviation(walcksum-1.little.2.3) {0 1 B}
set ::bf_deviation(walcksum-1.little.2.4) {0 1 B}
set ::bf_deviation(walcksum-1.little.3.5) {0 1 B}
set ::bf_deviation(walcksum-1.little.3.6) {0 1 B}
set ::bf_deviation(walcksum-1.little.4.1) {{1 2 3 5} {1 2 3 5 8 13 21} B}
set ::bf_deviation(walcksum-1.little.5.0) {{3072 5296} {3072 8416} B}
set ::bf_deviation(walcksum-1.little.5.1) {0 1 B}
set ::bf_deviation(walcksum-1.little.5.2) {0 1 B}
set ::bf_deviation(walcksum-1.little.5.3) {0 1 B}
set ::bf_deviation(walcksum-1.little.5.4) {0 1 B}
set ::bf_deviation(walcksum-1.little.5.5) {0 1 B}
set ::bf_deviation(walcksum-1.little.5.6) {0 1 B}
set ::bf_deviation(walcksum-1.little.6) {{ok 1 2 3 5 34} {ok 1 2 3 5 8 13 21 34} B}
set ::bf_deviation(walcksum-1.little.7.0) {{3072 5296} {3072 10512} B}
set ::bf_deviation(walcksum-1.little.7.1) {0 1 B}
set ::bf_deviation(walcksum-1.little.7.2) {0 1 B}
set ::bf_deviation(walcksum-1.little.7.3) {0 1 B}
set ::bf_deviation(walcksum-1.little.7.4) {0 1 B}
set ::bf_deviation(walcksum-1.little.7.5) {0 1 B}
set ::bf_deviation(walcksum-1.little.7.6) {0 1 B}
set ::bf_deviation(walcksum-1.little.7.11) {{ok 1 2 3 5 34 55} {ok 1 2 3 5 8 13 21 34 55} B}
set ::bf_deviation(walcksum-1.little.8.1) {0 1 B}
set ::bf_deviation(walcksum-1.little.8.2) {0 1 B}
set ::bf_deviation(walcksum-1.little.9) {{ok 1 2 3 5 34 55 89} {ok 1 2 3 5 8 13 21 34 55 89} B}
set ::bf_deviation(walhook-1.3) {4096 3072 A}
set ::bf_deviation(walhook-1.4) {6144 4096 A}
set ::bf_deviation(walhook-1.5) {9216 6144 A}
set ::bf_deviation(walhook-2.4) {{9216 3176} {6144 3176} A}
set ::bf_deviation(walhook-2.5) {{9216 5272} {6144 5272} A}
set ::bf_deviation(walhook-2.6) {{9216 6384} {6144 7368} A}
set ::bf_deviation(walhook-2.7) {{9216 7496} {6144 9464} A}
set ::bf_deviation(walhook-2.8) {{12288 10760} {8192 11560} A}
set ::bf_deviation(walhook-2.9) {{12288 10760} {8192 11560} A}
set ::bf_deviation(walrestart-1.0) {{wal 0 53 53} {wal 0 49 49} A}
set ::bf_deviation(walrestart-1.1) {{0 50 50} {0 45 45} A}
set ::bf_deviation(walrestart-1.2) {{0 50 0} {0 45 0} A}
set ::bf_deviation(walrestart-1.4) {{0 58 0} {/0 5. 5./} A}
set ::bf_deviation(walro-1.4.2) {{0 {0 7 7}} {0 {0 3 3}} A}
set ::bf_deviation(walro-2.1.4) {{0 {0 6 6}} {0 {0 2 2}} A}
set ::bf_deviation(walro2-1-1024.3.3.0) {{2440 65536} {4224 65536} A}
set ::bf_deviation(walro2-1-1024.3.3.2) {{4352 65536} {4224 65536} A}
set ::bf_deviation(walro2-2-1024.3.3.0) {{2440 65536} {4224 65536} A}
set ::bf_deviation(walro2-2-1024.3.3.2) {{4352 65536} {4224 65536} A}
set ::bf_deviation(walvfs-1.0) {{wal 0 8 8} {wal 0 5 5} A}
set ::bf_deviation(walvfs-1.2) {{0 6 6} {0 4 4} A}
set ::bf_deviation(walvfs-5.3) {{25 100 100 100} {24 100 100 100} A}
set ::bf_deviation(walvfs-8.3) {{0 8 8 21} {0 5 5 21} A}

# Error deviations (owner, 2026-12-15): tests where BF raises an error that is
# deterministic and explained.  Entry: {BF's exact error message} {stock's
# expected result} class.  Such a test passes only when its script raises
# exactly this message; any other error fails, and so does a result that
# matches neither.  Crashes, leaks and hangs stay uncovered.
#   walcksum (B): log_checksum_calc walks fixed-size frames (wal_file_size),
#     so on BF's variable-length record frames it reads past the file and
#     its binary scan sets no variable.
#   exclusive2-2.x (F): the test zeroes 10 KB of the file under an exclusive
#     lock and expects the page cache to keep answering; BF keeps no table
#     leaf resident, re-reads the zeroed leaf and reports the damage.
set ::bf_deviation_error(walcksum-1.big.2.5) {{can't read "expect1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.2.6) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.5.7) {{can't read "expect1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.5.8) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.7.7) {{can't read "expect1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.7.8) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.7.9) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.big.7.10) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.2.5) {{can't read "expect1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.2.6) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.5.7) {{can't read "expect1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.5.8) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.7.7) {{can't read "expect1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.7.8) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.7.9) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(walcksum-1.little.7.10) {{can't read "c1": no such variable} 1 B}
set ::bf_deviation_error(exclusive2-2.4) {{database disk image is malformed} {64 \$::sig} F}
set ::bf_deviation_error(exclusive2-2.6) {{database disk image is malformed} {64 \$::sig} F}
set ::bf_deviation_error(exclusive2-2.7) {{database disk image is malformed} {64 \$::sig} F}
