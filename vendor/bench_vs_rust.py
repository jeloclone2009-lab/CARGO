#!/usr/bin/env python3
# Truck vs Rust vs C: compile speed and runtime on equivalent programs.
#   python3 bench_vs_rust.py [runs]
# Compiles bench/primes_{sieve,trial} in all three languages with -O and
# times both the compiler wall-clock and the program runtime (median of
# `runs` runs). Rust: rustc 1.83 (release profile). Truck: the self-hosted
# compiler (truck2) with default -O2. C: clang -O2.

import statistics
import subprocess
import sys
import time
import os

ROOT = os.path.dirname(os.path.abspath(__file__))
RUNS = int(sys.argv[1]) if len(sys.argv) > 1 else 5

ENV = os.environ.copy()
OPT = "/home/z/my-project/work/opt"
ENV["PATH"] = f"{OPT}/debroot/usr/lib/llvm-19/bin:{OPT}/rust-installed/bin:" + ENV["PATH"]
ENV["LD_LIBRARY_PATH"] = f"{OPT}/debroot/usr/lib/x86_64-linux-gnu:{OPT}/rust-installed/lib:" + ENV.get("LD_LIBRARY_PATH", "")

def run(cmd, **kw):
    return subprocess.run(cmd, cwd=ROOT, env=ENV, capture_output=True, **kw)

def median_time(cmd, n=RUNS):
    ts = []
    for _ in range(n):
        t0 = time.perf_counter()
        r = run(cmd)
        dt = time.perf_counter() - t0
        if r.returncode != 0:
            return None, r
        ts.append(dt)
    return statistics.median(ts), r

PROGS = ["primes_sieve", "primes_trial", "vec_add", "vec_add_f32", "dot_f32", "matmul_f32"]
rows = []

for p in PROGS:
    # --- compile speed (wall clock, cold output path) -----------------------
    t_truck, r = median_time(["./truck2", f"bench/{p}.truck", "-o", f"/tmp/bench_{p}_truck"])
    if t_truck is None:
        print("TRUCK COMPILE FAIL", p, r.stderr.decode()[:400]); sys.exit(1)
    t_rust, r = median_time(["rustc", "-O", f"bench/{p}.rs", "-o", f"/tmp/bench_{p}_rs"])
    if t_rust is None:
        print("RUSTC COMPILE FAIL", p, r.stderr.decode()[:400]); sys.exit(1)
    t_clang, r = median_time(["gcc", "-O2", "-ffp-contract=off", f"bench/{p}.c", "-o", f"/tmp/bench_{p}_c"])
    if t_clang is None:
        print("CLANG COMPILE FAIL", p, r.stderr.decode()[:400]); sys.exit(1)

    # --- runtime -------------------------------------------------------------
    rt_truck, r1 = median_time([f"/tmp/bench_{p}_truck"])
    rt_rust, r2 = median_time([f"/tmp/bench_{p}_rs"])
    rt_clang, r3 = median_time([f"/tmp/bench_{p}_c"])
    out_t, out_r, out_c = r1.stdout.decode().strip(), r2.stdout.decode().strip(), r3.stdout.decode().strip()
    if not (out_t == out_r == out_c):
        print("OUTPUT MISMATCH", p, out_t, "|", out_r, "|", out_c); sys.exit(1)

    rows.append((p, t_truck, t_rust, t_clang, rt_truck, rt_rust, rt_clang, out_t))

# --- large-file compile: the self-hosted compiler compiling itself (-O0) -----
t_big, r = median_time(["./truck2", "self/truck.truck", "-O0", "-o", "/tmp/bench_self_truck"], n=3)
if t_big is None:
    print("SELF COMPILE FAIL", r.stderr.decode()[:400]); sys.exit(1)

print()
print("=== compile speed (wall clock, median of %d) ===" % RUNS)
print("%-14s %10s %10s %10s   %s" % ("program", "truck", "rustc -O", "clang -O2", "winner"))
for p, tt, tr, tc, *_ in rows:
    print("%-14s %9.0fms %9.0fms %9.0fms   %s" % (
        p, tt * 1000, tr * 1000, tc * 1000,
        "truck" if tt < tr else "rust"))
print("%-14s %9.0fms %9s %9s   (truck only: self-hosted compiler, ~428KB / 15k lines)" % ("self", t_big * 1000, "-", "-"))

print()
print("=== runtime (median of %d) ===" % RUNS)
print("%-14s %12s %12s %12s   %s" % ("program", "truck", "rust -O", "clang -O2", "speedup vs rust"))
for p, _, _, _, rt, rr, rc, out in rows:
    print("%-14s %11.1fms %11.1fms %11.1fms   %.2fx  [%s]" % (
        p, rt * 1000, rr * 1000, rc * 1000, rr / rt, out))
