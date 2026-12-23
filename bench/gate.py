#!/usr/bin/env python3
"""The correctness gate, in one command, in parallel.

    python3 bench/gate.py            # quick tier: the per-change gate (~1-2 min)
    python3 bench/gate.py --full     # the pre-commit gate (a few minutes)
    python3 bench/gate.py --full --perturb all   # + difftest under MALLOC_PERTURB_

Every checker in bench/ runs as a task on a pool sized to the machine, against a
SNAPSHOT of the build/ binaries copied into a private tmpfs work dir -- so
rebuilding build/, or editing bench/, while a gate runs cannot change what the
gate tests.  (The old sequential scripts took about two hours for the full set,
and forbade touching build/ or bench/ meanwhile.)  The shell scripts remain the
reference definition of each suite; bench/difftest.py re-implements the
differential ones exactly, in parallel.

Tasks, per tier (quick = fewer seeds):
  codec       test/bf/wal_codec_test.c
  difftest    stress + stress_buf (base, ring, group8, promo100) + xtable
  repro       torn_tail_repro, recover_repro (release + SQLITE_DEBUG), ckpt_repro,
              fullpage_reset_repro (M2, two connections), region_repro (C4b)
  crash       crash_oracle.py sharded by seed: default, cycling ring, group 8,
              promotion 100, SQLITE_DEBUG
  powerloss   powerloss_oracle.py: FULL, NORMAL, FULL+group 8, FULL+ring
  ring        ring_repro.sh (full tier only: needs the harness dataset)
  stale_ckpt  stale_ckpt_repro.c: a stale-cache checkpoint must not erase another
              connection's committed record frames (2026-10-13)
  crossgen    crossgen_repro.c: a reader crosses a log restart incrementally (C4d)
  restore_serve  restore_serve_repro.c: a scan restored after a write through
              another cursor must not skip or repeat rows (2026-12-22)
  recover_heap  recover_heap_repro.c: recovery with a record frame at a wal-index
              block start, in a process with a used heap (2026-10-17)
  mt:crash    mt_oracle.c crash mode: SIGKILL a threaded workload 10x, recover,
              check atomicity + acknowledged-commit durability (quick 1, full 4 seeds)
  mt:power    the same with power cuts (unsynced writes reverted: all / torn),
              NORMAL (survivors = per-thread prefix) and FULL (acked survive)
  mt          mt_sweep.sh (BEGIN CONCURRENT on real threads, invariant oracle):
              quick = 1 seed, full = 4 seeds, 9 configurations each
  mconn       mconn_sweep.sh (ONE writer, N readers, WAL: the thesis concurrency
              model): quick = 3 seeds, full = 12 seeds + SQLITE_DEBUG 2 seeds
  mt:*, mwriter  BEGIN CONCURRENT -- only with --concurrent (out of thesis
              scope since 2026-10-25)
  mwriter     mwriter_sweep.sh (BEGIN CONCURRENT, K writers, serialisability model):
              quick = 2 seeds x {plain, checkcommit}; full = 4 seeds x {plain,
              checkcommit, norange} + SQLITE_DEBUG 2 seeds

Needs build/{sqlite3, sqlite3_buf, sqlite3_stock, sqlite3_dbg, sqlite3.c}; the
power-loss driver is compiled into build/plvfs when sqlite3.c is newer than it.
The stale_ckpt, mwriter and mt drivers are compiled per run, inside their tasks, from
a snapshot of sqlite3.c (so they overlap difftest and can never be stale).
"""
import argparse, os, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor, as_completed

BENCH = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(BENCH)
BUILD = os.path.join(ROOT, "build")


def sh(cmd, env=None, cwd=None):
    t = time.time()
    p = subprocess.run(cmd, shell=True, capture_output=True, text=True, env=env, cwd=cwd)
    return p.returncode, (p.stdout + p.stderr), time.time() - t


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--full", action="store_true")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--keep", action="store_true", help="keep the work dir")
    ap.add_argument("--concurrent", action="store_true",
                    help="also run the BEGIN CONCURRENT sweeps (mwriter, mt:*); "
                         "out of thesis scope since 2026-10-25 (owner)")
    ap.add_argument("--perturb", choices=["none", "most", "all"], default=None,
                    help="run tasks under MALLOC_PERTURB_ (default: most on --full, "
                         "none on quick; 'most' skips the long difftest)")
    a = ap.parse_args()
    full = a.full

    work = tempfile.mkdtemp(prefix="bfgate.", dir="/tmp")
    bins = {}
    for name in ("sqlite3", "sqlite3_buf", "sqlite3_stock", "sqlite3_dbg"):
        src = os.path.join(BUILD, name)
        if not os.access(src, os.X_OK):
            sys.exit(f"MISSING: {src} (see CLAUDE.md 'Build & test')")
        # A binary older than the amalgamation tests old code: refuse
        # (2026-10-17: sqlite3_buf was four days stale under a green gate).
        if os.path.getmtime(src) < os.path.getmtime(os.path.join(BUILD, "sqlite3.c")):
            sys.exit(f"STALE: {src} is older than build/sqlite3.c -- rebuild it "
                     "(bench/stress_buf.sh has the sqlite3_buf command)")
        dst = os.path.join(work, name)
        shutil.copy2(src, dst)
        bins[name] = dst
    # power-loss driver: rebuild only when the amalgamation changed
    plvfs = os.path.join(BUILD, "plvfs")
    amal = os.path.join(BUILD, "sqlite3.c")
    if not os.path.exists(plvfs) or os.path.getmtime(plvfs) < os.path.getmtime(amal):
        rc, out, _ = sh(f"cc -O1 -DSQLITE_BF_INSERT_BUFFERING -DSQLITE_THREADSAFE=0 "
                        f"-I{BUILD} -o {plvfs} {BENCH}/powerloss/plvfs.c {amal} -lm")
        if rc: sys.exit("plvfs build failed:\n" + out)
    shutil.copy2(plvfs, os.path.join(work, "plvfs"))
    bins["plvfs"] = os.path.join(work, "plvfs")

    amal_snap = os.path.join(work, "sqlite3.c")
    shutil.copy2(amal, amal_snap)
    B, ST, DBG = bins["sqlite3_buf"], bins["sqlite3_stock"], bins["sqlite3_dbg"]
    def ccdrv(out, src, flags):
        return (f"cc {flags} -DSQLITE_BF_INSERT_BUFFERING -I{BUILD} -I{ROOT}/src "
                f"-o {work}/{out} {BENCH}/{src} {amal_snap} -lm -lpthread")
    tasks = []   # (name, shell command)

    def add(name, cmd): tasks.append((name, cmd))

    add("codec", f"cc -O2 -I{ROOT}/src -o {work}/codec {ROOT}/test/bf/wal_codec_test.c "
                 f"&& {work}/codec")
    # difftest is the long pole: give it every core.  The other tasks finish in
    # ~30 s and briefly oversubscribe; measured, half the machine sat idle for
    # three minutes when difftest had only half of it.
    dj = a.jobs
    add("difftest", f"python3 {BENCH}/difftest.py {'' if full else '--quick'} --jobs {dj} "
                    f"--buf {B} --stock {ST} --bf-shell {bins['sqlite3']} "
                    f"--work {work}/diff")
    # The BENCHMARKED configuration (bench/harness/build_suts.sh): BEGIN
    # CONCURRENT compiled out.  Every other task tests the default build, and
    # 2026-10-24 found this one no longer compiled (pPager->pAllRead).
    noconc = (f"cc -O2 -DSQLITE_OMIT_CONCURRENT -DSQLITE_BF_INSERT_BUFFERING "
              f"-DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_DQS=0 -DSQLITE_ENABLE_FTS4 "
              f"-DSQLITE_ENABLE_RTREE -I{BUILD} -I{ROOT}/src -o {work}/sqlite3_noconc "
              f"{BUILD}/shell.c {amal_snap} -lm -lz")
    add("difftest:noconc", f"{noconc} && python3 {BENCH}/difftest.py --quick --suite buf "
                           f"--jobs 2 --buf {work}/sqlite3_noconc --stock {ST} "
                           f"--work {work}/diff_noconc")
    # Invariant audit (SQLITE_BF_AUDIT, 2026-10-24): a debug build that checks the
    # record cache against the log after every commit, rollback and rebuild,
    # and aborts AT the event -- the differential oracle only sees a bug once a
    # wrong answer reaches a SELECT.  Mutation-checked: without the
    # discard-carry fix it aborts at the ROLLBACK, naming the lost key.
    audit = (f"cc -O0 -g -DSQLITE_DEBUG -DSQLITE_BF_AUDIT -DSQLITE_BF_INSERT_BUFFERING "
             f"-DSQLITE_ENABLE_FTS4 -DSQLITE_ENABLE_RTREE -I{BUILD} -I{ROOT}/src "
             f"-o {work}/sqlite3_audit {BUILD}/shell.c {amal_snap} -lm -lz")
    add("audit:difftest", f"{audit} && python3 {BENCH}/difftest.py --quick --suite buf "
                          f"--variant base,group8,ring{',promo100,readfull,adaptive' if full else ''} "
                          f"--jobs 2 --buf {work}/sqlite3_audit --stock {ST} "
                          f"--work {work}/diff_audit")
    add("repro:torn_tail", f"sh {BENCH}/torn_tail_repro.sh {B} && "
                           f"sh {BENCH}/torn_tail_repro.sh {DBG}")
    add("repro:recover", f"sh {BENCH}/recover_repro.sh {B} {2000 if full else 250} && "
                         f"sh {BENCH}/recover_repro.sh {DBG} 250")
    add("repro:ckpt", f"sh {BENCH}/ckpt_repro.sh {B}")
    add("repro:region", f"sh {BENCH}/region_repro.sh {B} {ST} && "
                        f"sh {BENCH}/region_repro.sh {DBG} {ST}")
    add("repro:discard_carry", f"sh {BENCH}/discard_carry_repro.sh {B} {ST} && "
                               f"sh {BENCH}/discard_carry_repro.sh {DBG} {ST}")
    add("repro:savepoint_carry", f"sh {BENCH}/savepoint_carry_repro.sh {B} {ST} && "
                                 f"sh {BENCH}/savepoint_carry_repro.sh {DBG} {ST}")
    add("repro:fullpage_reset", f"sh {BENCH}/fullpage_reset_repro.sh {B} {ST} && "
                                f"sh {BENCH}/fullpage_reset_repro.sh {DBG} {ST}")

    # crash oracle, sharded: (label, env extras, seeds)
    if full:
        crash = [("default", "", range(1, 41)), ("ring", 'BF_PRAGMAS="PRAGMA bf_cache_size=262144;"', range(1, 31)),
                 ("group8", "BF_GROUP=8", range(1, 41)),
                 ("promo100", 'BF_PRAGMAS="PRAGMA bf_promotion_rate=100; PRAGMA bf_scan_promotion=100;"', range(41, 61)),
                 ("debug", f"BUF={DBG}", range(1, 9))]
        shard = 5
    else:
        crash = [("default", "", range(1, 5)), ("group8", "BF_GROUP=8", range(1, 4)),
                 ("ring", 'BF_PRAGMAS="PRAGMA bf_cache_size=262144;"', range(1, 3))]
        shard = 2
    for label, extra, seeds in crash:
        seeds = list(seeds)
        for i in range(0, len(seeds), shard):
            part = seeds[i:i + shard]
            d = f"{work}/crash_{label}_{part[0]}"
            add(f"crash:{label}:{part[0]}-{part[-1]}",
                f"mkdir -p {d} && BUF={B} STOCK={ST} WORK={d} {extra} "
                f"python3 {BENCH}/crash_oracle.py {' '.join(map(str, part))}")

    pl = [("FULL", "FULL", ""), ("NORMAL", "NORMAL", ""),
          ("FULL+group8", "FULL", "PRAGMA bf_deferred_commit=8;"),
          ("FULL+ring", "FULL", "PRAGMA bf_cache_size=262144;")]
    for label, sync, extra in (pl if full else pl[:1] + pl[2:3]):
        for seed in (range(1, 5) if full else range(1, 2)):
            d = f"{work}/pl_{label}_{seed}"
            add(f"powerloss:{label}:{seed}",
                f"mkdir -p {d} && PLVFS={bins['plvfs']} BUF={B} STOCK={ST} WORK={d} "
                f"SYNC={sync} BF_PRAGMAS='{extra}' RUNS={5 if full else 3} "
                f"python3 {BENCH}/powerloss/powerloss_oracle.py {seed}")
    if full:
        add("ring_repro", f"sh {BENCH}/ring_repro.sh")

    add("repro:stale_ckpt", ccdrv("stale_ckpt", "stale_ckpt_repro.c", "-O1") +
        f" && {work}/stale_ckpt {work}/stale_ckpt.db")
    add("repro:restore_serve", ccdrv("restore_serve", "restore_serve_repro.c", "-O1") +
        f" && {work}/restore_serve {work}/restore_serve.db")
    add("repro:crossgen", ccdrv("crossgen", "crossgen_repro.c", "-O1") +
        f" && {work}/crossgen {work}/crossgen.db")
    add("repro:recover_heap", ccdrv("recover_heap", "recover_heap_repro.c", "-O1") +
        f" && {work}/recover_heap {work}/recover_heap.db")
    # mconn: the concurrency the thesis claims (owner, 2026-10-25): ONE writer,
    # N readers, WAL mode, each connection with its own cache.  Built like the
    # benchmarked build (OMIT_CONCURRENT).  Deterministic: a failure replays.
    mc = ccdrv("mconn_bf", "mconn_oracle.c", "-O1 -g -DSQLITE_OMIT_CONCURRENT")
    if full:
        add("mconn:release", f"{mc} && SEEDS=1 SEEDE=12 bash {BENCH}/mconn_sweep.sh {work}/mconn_bf")
        add("mconn:debug", ccdrv("mconn_dbg", "mconn_oracle.c",
                                 "-O0 -g -DSQLITE_DEBUG -DSQLITE_OMIT_CONCURRENT") +
            f" && SEEDS=1 SEEDE=2 NOPS=8000 bash {BENCH}/mconn_sweep.sh {work}/mconn_dbg")
    else:
        add("mconn:release", f"{mc} && SEEDS=1 SEEDE=3 bash {BENCH}/mconn_sweep.sh {work}/mconn_bf")
    # ---- BEGIN CONCURRENT (multi-writer): only with --concurrent ----
    if a.concurrent:
        # mwriter: each task builds its own driver, then runs one shard of the sweep.
        mw = ccdrv("mw_bf", "mwriter_oracle.c", "-O1 -g")
        if full:
            add("mwriter:release", f"{mw} && SEEDS=1 SEEDE=4 MODES='plain checkcommit norange' "
                                   f"bash {BENCH}/mwriter_sweep.sh {work}/mw_bf")
            add("mwriter:debug", ccdrv("mw_bf_dbg", "mwriter_oracle.c", "-O0 -g -DSQLITE_DEBUG") +
                f" && SEEDS=5 SEEDE=6 MODES='plain checkcommit' NOPS=12000 "
                f"bash {BENCH}/mwriter_sweep.sh {work}/mw_bf_dbg")
        else:
            add("mwriter:release", f"{mw} && SEEDS=1 SEEDE=2 MODES='plain checkcommit' "
                                   f"bash {BENCH}/mwriter_sweep.sh {work}/mw_bf")
        # MT_SMALL=1 everywhere: no page-sized values, which trip an UPSTREAM
        # begin-concurrent free-list bug under load (plan 2026-10-17).
        # mt: REAL threads (bench/mt_oracle.c), the only check that runs commits,
        # checkpoints and catch-ups at the same time.  Timing-dependent: a race
        # shows in a few percent of runs, so it is a net, not a proof.
        mt = ccdrv("mt_bf", "mt_oracle.c", "-O1 -g")
        if full:
            add("mt:release", f"{mt} && MT_SMALL=1 SEEDS=1 SEEDE=4 bash {BENCH}/mt_sweep.sh {work}/mt_bf")
        else:
            add("mt:release", f"{mt} && MT_SMALL=1 SEEDS=1 SEEDE=1 bash {BENCH}/mt_sweep.sh {work}/mt_bf")
        # mt crash mode: SIGKILL the threaded workload, recover IN the long-lived
        # parent (a used heap: recover_heap_repro's bug), check atomicity and that
        # every acknowledged commit survived.  Its own driver build: the sweep task
        # above may still be running from the same binary path.
        mtc = ccdrv("mt_crash", "mt_oracle.c", "-O1 -g")
        mtp = ccdrv("mt_power", "mt_oracle.c", "-O1 -g")   # its own binary: tasks overlap
        nk = 4 if full else 1
        add("mt:crash", f"{mtc} && for s in $(seq 1 {nk}); do "
                        f"MT_SMALL=1 MT_KILL_MS=300 MT_ITERS=10 {work}/mt_crash {work}/mtc$s.db $s 4 1000000 "
                        f"|| exit 1; done")
        # Power cuts (same driver, MT_POWER): unsynced writes reverted -- all, or
        # torn at sectors.  FULL: every acknowledged commit survives; NORMAL: the
        # survivors are a per-thread prefix.  Atomicity and the invariant always.
        add("mt:power", f"{mtp} && for s in $(seq 1 {nk}); do for m in all torn; do "
                        f"MT_SMALL=1 MT_POWER=$m MT_KILL_MS=300 MT_ITERS=6 {work}/mt_power "
                        f"{work}/mtp$s$m.db $s 4 1000000 || exit 1; "
                        f"MT_SMALL=1 MT_FULL=1 MT_POWER=$m MT_KILL_MS=300 MT_ITERS=6 {work}/mt_power "
                        f"{work}/mtpf$s$m.db $s 4 1000000 'PRAGMA synchronous=FULL;' || exit 1; "
                        f"done; done")

    print(f"gate: {'FULL' if full else 'quick'} tier, {len(tasks)} tasks, "
          f"{a.jobs} workers, snapshot in {work}", flush=True)
    t0 = time.time()
    results = []
    # One slot per task class that matters: the tasks are processes, and the
    # short ones finish while difftest (which runs its own pool) is still going.
    # MALLOC_PERTURB_ (2026-10-17): every allocation starts as junk, not zeros.
    # Each oracle recovers / opens in a fresh process, whose heap is zeros, so a
    # read of uninitialised memory passes there and fails in any long-lived
    # process: walIndexRecover's scratch buffer did exactly that.
    perturb = a.perturb or ("most" if full else "none")
    penv = dict(os.environ, MALLOC_PERTURB_="165")
    def env_for(name):
        if perturb == "all" or (perturb == "most" and name != "difftest"):
            return penv
        return None
    print(f"gate: MALLOC_PERTURB_ on {perturb} tasks", flush=True)
    with ThreadPoolExecutor(max_workers=a.jobs) as ex:
        futs = {ex.submit(sh, cmd, env_for(name)): name for name, cmd in tasks}
        for f in as_completed(futs):
            name = futs[f]
            rc, out, dt = f.result()
            last = [l for l in out.strip().split("\n") if l.strip()][-1:] or [""]
            print(f"{'PASS' if rc == 0 else 'FAIL'}  {name:28} {dt:6.1f}s  {last[0][:90]}",
                  flush=True)
            results.append((name, rc, out))
    bad = [r for r in results if r[1] != 0]
    for name, rc, out in bad:
        print(f"\n===== {name} (exit {rc}) =====")
        print("\n".join(l for l in out.split("\n")
                        if l.startswith(("FAIL", "DIVERG", "BUG", "SETUP", "ERR", "Error"))
                        or "error" in l.lower())[:3000] or out[-3000:])
    print(f"\n{'GATE GREEN' if not bad else 'GATE RED'}: {len(results) - len(bad)}/"
          f"{len(results)} tasks passed in {time.time() - t0:.0f}s")
    if not bad and not a.keep:
        shutil.rmtree(work, ignore_errors=True)
    else:
        print(f"work dir kept: {work}")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
