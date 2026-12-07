# Logistics / truck — Roadmap to a self-hosted compiler

## Where we are

| Piece | State |
|---|---|
| Language v1.0 + v1.1 spec | done (ptr, slice, fat `str`, extern, import, make/drop, convert, argv `main`) |
| Seed compiler `truck.cpp` (C++ -> LLVM) | done, tested on LLVM 17+ (CI here: LLVM 19) |
| Standard library `std/` (str, buf, io with `report`, sys, lists) | done |
| `self/truck.truck` — the self-hosted compiler, ONE Logistics file (v1.2.1) | **done** — eight sections in dependency order: tokens, ast, lexer (byte-identical `--dump-tokens`), boxes (parser, identical AST dump + errors), sema (identical `--dump-diags`/`--dump-typed`), irgen (behaviorally identical IR), loader (imports + merge), driver (full CLI). Merged from the split sources in v1.2.1; all 110 corpus files byte-identical (4 dump modes + IR) against the pre-merge binary |
| Bootstrap | **done** — fixpoint reached: truck1 and truck2 emit byte-identical IR; the corpus runs on truck2 |
| Differential fuzzing | **done** — mutated corpus + token soup, seed vs truck2 on all four dump modes |
| Multi-error syntax recovery | **done** — seed and `boxes.truck` both record every error and resync at line starts |
| v1.2 LVC (checklists + loops) | **done** — `check ALL/ANY/NONE`, groups, `passed`/`failed` + `result`, `route`/`repeat`/`until`/`cycle`, `skip`/`abort`/`handoff`; both compilers, `tests/lvc/` |
| v1.2 LCS (custody, phases 1–5) | **done (subset)** — `cargo` ownership, `transfer`, `release`, `transit`, `warehouse`, `manifest`; automatic cleanup for `make`/`transfer` locals; `tests/custody/` |

Method for every phase: **write each phase in Logistics, and diff the two outputs on the whole corpus.** The seed stays the frozen bootstrap oracle.

## Phase 5 — `irgen.truck` (code generator) — DONE

- Emits **textual LLVM IR** into StrBufs (records -> `%rec.Name`, fat `{ ptr, i64 }` for `str`/`slice`, entry-block allocas, `@.str.N` constants, bounds checks + `llvm.trap`, `calloc`/`free`, `@truck.streq` via `memcmp`, `nsw` arith, the seed's `alwaysinline`/`inlinehint` size heuristic, `@truck.init` + C `main` wrapper). clang/llc do optimization and machine code; no LLVM-C bindings needed.
- Float literals become hex doubles: `strtod` (same libc call the seed's lexer uses), then the bits are read back through `addr` + `convert ptr<byte>` — no bit-cast in the language yet.
- Record sizes/alignments are computed in Logistics (natural alignment); they match LLVM's layout for these scalar types on x86_64 and aarch64, so `make` sizes are portable.
- Temp names (`%t.N`, blocks `b.N`) contain dots, so they can never collide with user identifiers.
- **Verification is behavioral**: `test_irgen.sh` compiles every corpus program two ways (seed binary vs `irgendump` IR + `clang -O2/-O0`) and requires identical stdout and exit codes — 36 cases incl. traps (`llvm.trap` -> SIGILL), exit codes, `--unchecked`, argv, and `tests/programs/` covering every statement, operator, convert pair, default args, short-circuit side effects, calloc zeroing and rvalue field reads.
- The loader moved from `semadump.truck` into `self/loader.truck`, shared by `semadump`, `irgendump` and the driver (outputs unchanged, all suites re-verified).

## Phase 6 — driver and loader (`truck.truck`) — DONE

- Same CLI as the seed: `-o -c --emit-ll -O0..3 -I -l -L --unchecked --dump-tokens --dump-ast --dump-diags --dump-typed -h`, identical usage text, unknown-option handling and exit codes.
- Import resolution with `-I` and canonical-path dedup (`loader.truck`), global record-name prescan across files, multi-file merge in dependency order, sorted diagnostics.
- Pipeline: load -> sema -> sorted errors -> IrGen -> `<stem>.truck.ll` -> `clang -O<n> -c` -> `<stem>.truck.o` -> `cc -o <exe>` -> temporaries removed. `--emit-ll`/`-c` stop early like the seed.
- All 332 dump-mode comparisons (every project file x 4 modes) are byte-identical between the seed and the self-hosted driver; error paths print identical stderr.

## Phase 7 — bootstrap — DONE

1. **stage0:** seed compiles `self/truck.truck` -> `truck1`.
2. **stage1:** `truck1` compiles `self/truck.truck` -> `truck2`.
3. **fixpoint:** IR emitted by `truck1` and `truck2` for the same input is byte-identical (`test_bootstrap.sh` checks 5 inputs incl. `self/truck.truck`, `std/io.truck` and `std/str.truck`), so `truck3 == truck2` and the bootstrap is closed.
4. The whole runnable corpus runs on `truck2` with identical stdout/exit codes; diagnostics identical; the seed is now the frozen bootstrap compiler.

## Phase 8 — hardening — DONE (perf items measured, deferred by the roadmap's own gate)

- **Differential fuzzing** (`tests/fuzz.py`, `test_fuzz.sh`): mutated corpus files (truncate/byte flip/token insert/line delete/line duplicate) and random token soup, seed vs `truck2`, all four dump modes, stdout + exit code compared, crashes counted as failures. 1600 comparisons, 0 mismatches.
- **Error recovery**: both parsers now record *every* syntax error and resynchronize at the next token that starts its own line (`col == 1`), so one compile reports several errors (`"N error(s)"` on the compile path). Verified identical between seed and `boxes.truck`; all suites re-verified and the bootstrap re-run.
- **Memory/performance**: measured instead of guessed. Full self-compile end-to-end (frontend + clang `-O2` + link) is ~2.4 s on both compilers; the Logistics frontend alone (lex+parse+sema+IR text for the whole compiler) is ~20 ms. Linear symbol search is not a bottleneck, so the arena allocator and hash-map symbol tables stay deferred exactly as the roadmap intended ("swap in a hash map later if profiling asks for it").

## Phase 9 — language v1.2 (after self-hosting)

**Shipped in v1.2:**

- **LVC (Logistics Verification Control)** — `check ALL|ANY|NONE { "name": bool-expr; group g POLICY { ... }; passed { ... }; failed { ... } }`, with the built-in `CheckResult`/`CheckFailure` records and exhaustive evaluation. Loops: `route x in xs`, `route i, x in xs`, `repeat n as i`, `until cond`, `cycle`, and loop control `skip`/`handoff` (continue) and `abort` (break). Diagnostics E040–E046. Implemented in the seed and in `self/lexer.truck`, `boxes.truck`, `sema.truck`, `irgen.truck`; tests in `tests/lvc/`.
- **LCS (Logistics Custody System), phases 1–5 subset** — `cargo` ownership, `transfer` (E028 on use after move), `release` (E029 on reuse/double release), `transit` parameter types (E030/E033), `warehouse` regions and `manifest` grouped ownership. Automatic cleanup (reverse declaration order, guarded by per-resource `own.<name>` flags) is generated for `cargo` locals initialized by `make`/`transfer` and for heap-valued `manifest` fields, at scope exit, early `deliver`, `break`/`continue`/`abort`/`skip`/`handoff`, checklist handlers and `warehouse` blocks; `test_heap.sh` proves calloc == free and `test_asan.sh` runs everything under AddressSanitizer/LeakSanitizer. Custody model: one owner per allocation; a plain copy is a non-owning alias (E033 on `drop`/`release`, E030 on `transfer` of an alias), assignment moves an owned `cargo` source into the destination, manifests own their fields as a unit (E033 on `drop m.field`, E036 on `m.field = ...`). Diagnostics E028/E029/E030/E033/E036 (E027 is covered by the existing E015). Implemented in both compilers; tests in `tests/custody/`.
- **The compiler rewritten in LVC style** — `self/`, `std/`, `demo.truck` and `example.truck` no longer use `if`/`else`, `loop`, `break` or `continue`: all 1,294 branches are `check ALL` checklists, all 195 iterations are `until`/`cycle` LVC loops, and loop exits use `abort`/`skip` (see CHANGELOG). The legacy statements stay supported for user programs and the corpus. Bootstrap fixpoint re-verified byte-identical on all 22 files after the rewrite; the full suite (run_tests, sema, irgen, bootstrap, fuzz 800 comparisons, heap, asan, v1.1 regression) passes.

**Deferred in v1.2, shipped in v1.5 (LCS phase 6):** mutable `transit_mut`
parameters (by-reference ABI; E022/E025 and E032 exclusivity within one call
and across `dispatch ALL` members), borrow-lifetime analysis for views
(E031/E034 — a view of an owned local or of a region resource must not
outlive its owner), region-escape rejection (E035), cleanup-conflict
rejection (E037) and transfer of individual manifest fields (`transfer
m.field`, E028 on later use). Arena allocation for warehouses stays a future
optimization; `seal`/global disposal is unchanged (v1.4's call-carrying
`deliver` keeps `seal` disposal manual).

## Phase 10 — single-file consolidation — DONE (v1.2.1)

- **One compiler file.** The eight split sources (`self/tokens.truck`, `ast.truck`, `lexer.truck`, `boxes.truck`, `sema.truck`, `irgen.truck`, `loader.truck` and the `truck.truck` driver) are merged into `self/truck.truck` (~12.2k lines), sections in dependency order (deps before dependents), each with its original header as a section banner; inter-file imports dropped, the six std imports hoisted and deduped at the top. Bodies are byte-for-byte the old ones (banners aside).
- **Dump tools removed.** `lexdump`/`parsedump`/`semadump`/`irgendump` were pre-merge dev harnesses; the compiler driver's own `--dump-tokens`/`--dump-ast`/`--dump-diags`/`--dump-typed`/`--emit-ll` modes print the same formats, so nothing else referenced them (verified by grep) and their functionality is unchanged.
- **Equivalence proof.** The pre-merge `truck2` and the post-merge `truck2` produce byte-identical output on all 110 corpus files in all four dump modes AND on `--emit-ll` IR — the merge changed packaging only, not one diagnostic, one AST or one IR line. Bootstrap re-run from the single file: truck1/truck2 IR fixpoint holds (seed self-compile of the 12.2k-line file: ~3.3 s).
- **Full suite re-verified:** run_tests (dumps + behavior), sema, irgen, bootstrap (fixpoint + corpus), fuzz 36,000 comparisons (6 seeds x 1500 rounds, 0 mismatches), heap (calloc == free), asan (clean), v1.1 behavioral regression.

**Still candidates for later v1.2 work:**

1. Generics / `list<T>` (kills the copy-pasted `ListInt`/`ListStr`/`ListPtr`).
2. Enums and tagged variants (replaces the `int kind` tag + one fat `Node`).
3. `else if` sugar (the grammar has none today; a frequent source of nested `else { if }`).
4. ~~Bitwise operators and shifts~~ — done in v1.7 as the word operators `band bor bxor bnot shl shr`.
5. Namespaces / modules instead of one global namespace + prefixes.
6. ~~Fixed-size arrays, `float32`~~ — done in v1.7 (`array<T, N>`, `float32` and the full fixed-width integer set); variadic `extern` (so `printf` works) and `switch`-style matching remain open.
7. ~~Full LCS borrow checker (lifetimes/regions) and transfer of individual manifest fields~~ — done in v1.5 (transit_mut with a by-reference ABI, E031/E032/E034/E035/E037, `transfer m.field`).

**Workflow for any new feature once self-hosted:** implement it in `truck.truck`, build with the current stage, and only then use the feature in `truck.truck`'s own source (a compiler can only compile what the previous stage understands). Update the spec and add corpus programs first.

## Phase 10 — tooling

- `truck fmt` (the parser already gives the AST; needs comments kept), `truck check` (diagnostics only), `truck test`.
- A tiny package/build file (`truck.build`): sources, `-I`, libs.
- Editor support: diagnostics JSON output; later a language server reusing sema.
- More std: hash map, path/dir functions, `format`, process pipes.
- Targets: Windows, macOS, cross compilation via `--target`.

## Phase 11 — speed — DONE (v1.2.2)

Measured on LLVM 19, x86-64. Goal: faster compile AND faster execution, no
regression in diagnostics or codegen quality.

- **Where compile time goes** (self-compile, old pipeline): frontend ~40 ms,
  LLVM O2 middle-end+backend ~3.3 s, link ~16 ms. User programs: ~50 ms
  end-to-end, dominated by the same backend (~40 ms floor at ANY -O level).
- **`-O0` backend fix (seed)**: TargetMachine now gets
  `CodeGenOptLevel::None` for `-O0` (FastISel, like `clang -O0`). Seed
  self-compile: 3.31 s -> 0.47 s. `-O2` output byte-identical to before.
- **Bootstrap at `-O0`**: scripts (`run_tests.sh`, `test_bootstrap.sh`) and
  the README rebuild instructions build truck1/truck2 with `-O0`; two-stage
  bootstrap ~7 s -> ~1.0 s. User-program codegen quality is unaffected (the
  -O level of the compiling run always governs the emitted code).
- **`-mnative` (both compilers)**: opt-in host-CPU codegen. Seed resolves
  the CPU via `sys::getHostCPUName` (this libLLVM rejects the literal
  "native" CPU name); self-hosted passes `-march=native` to clang. Neutral
  on scalar workloads (~1%), more where vectorization applies.
- **Rejection by measurement**: `-O1` default (trial division +61% slower),
  `-O3` (no runtime gain, +4% compile), `llc`-only pipeline (no inlining).
  `-O2` stays the default.
- **Benchmarks shipped** in `bench/` (primes sieve + trial, Logistics and C
  twins; pi(2e6) = 148,933 verified on all builds): runtime parity with C
  (sieve 20.1 vs 20.2 ms, trial 158.4 vs 158.1 ms), user compile ~50 ms vs
  clang-on-C ~57 ms.

## Risks and open decisions

| Item | Decision |
|---|---|
| Textual IR vs LLVM-C | **Textual IR — confirmed and shipped in Phase 5.** |
| Fat `Node` vs waiting for variants | Keep the tagged `Node`; migrate in v1.2. |
| Float formatting | Hex doubles via `strtod` + byte reads (works today, arch-consistent for LE targets). |
| Parameters read-only, `else if` absent | Keep for now; revisit later. Bitwise ops shipped in v1.7 (`band bor bxor bnot shl shr`). |
| Hard dependency on `clang`/`llc` at runtime | Acceptable; a native backend is a separate project. |
| Arena / hash-map symbols | Deferred — profiling shows the frontend at ~20 ms for the whole compiler. |

## Suggested order of work

~~`sema.truck` -> seed dumps -> `tests/errors/`~~ -> ~~`irgen.truck` -> `tests/programs/`~~ -> ~~driver~~ -> ~~bootstrap~~ -> ~~fuzzing~~ -> v1.2.

## Phase 11 — SDL2 graphics + internet stack (v1.3, DONE)

- `std/sdl2`, `std/net`, `std/http`, `std/curl`, `std/web`, `std/html` as above.
- Headless-verifiable graphics test (probe squares + PPM readback).
- Heap-balanced network/HTML suite; C ABI records (`AddrInfo`, `SDL_*`)
  verified against live behavior (DNS resolution, SDL pixel formats).
- Function-pointer gap documented: callbacks are resolved with `dlsym`
  (curl write/header) until first-class ship addresses exist (future work).

### Phase 11.1 — JSON (v1.3.1, DONE)

- `std/json` — RFC 8259 in pure Logistics: strict `json_try` error channel,
  lenient `json_parse`, full accessor set, builders, compact + pretty
  encoders, parsed number text preserved byte-for-byte, surrogate-pair
  \\u decoding, depth limit.
- `tests/json_unit.truck` + `test_json.sh`: 60-assertion unit suite, heap
  balance under the heapcheck preload, `demo_json.truck` walkthrough.
- Suite-driven fixes: freeing array nodes no longer trips the key-slice
  bounds trap, the encoder no longer double-escapes control bytes, and
  scientific numbers without a fraction keep their mantissa (`5e-5`).

## Phase 12 — v1.7 numeric foundation (DONE)

The first implementation sprint of the "Logistics v1.7 — Numerical Foundation"
roadmap (spec: `Features to implement/numeric.MD`), implemented in BOTH
compilers and re-bootstrapped to fixpoint:

- **Numeric types**: `int8 int16 uint16 uint32 uint64 float32` added; `int64`,
  `uint8` and `float64` are documented aliases of `int`, `byte` and `float`
  (same type object, interchangeable, no conversions inserted). Extern
  signatures use the exact C ABI (`float32` -> C `float`, verified against
  libm `sqrtf` on both compilers).
- **Literal adaptation**: integer/char/float literals adopt the context's
  numeric type when the value provably fits; two bare literals keep the
  historical semantics (no corpus diagnostic changed).
- **Documented arithmetic policy**: integer arithmetic wraps (the `nsw`
  flags are gone), integer division/remainder by zero traps, shift counts
  outside `0..width-1` trap, `shr` is arithmetic/logical by signedness.
- **Bitwise words** `band bor bxor bnot shl shr` with precedence between the
  logical words and equality (deliberately not C's, so `a == 1 band b == 2`
  groups the comparisons).
- **Conversions**: the full numeric matrix through `convert<T>(e)`, with
  float->int implemented via the saturating `llvm.fptosi.sat` /
  `llvm.fptoui.sat` intrinsics (NaN -> 0, clamps at both ends — Rust `as`
  semantics). `convert<T>(expr)` also gains the bracketed form for
  ptr/slice/array targets, and `ptr<array<T, N>> -> slice<T>` builds a
  borrowing view without copying.
- **Fixed-size arrays** `array<T, N>`: inline value storage (globals, locals,
  records and manifests), array literals with element adaptation, bounds-
  checked indexing (constant bound, trap outside `0..N-1`), `route` over
  arrays, decay to a borrowing `slice<T>` at call arguments, `transit_mut`
  writable borrows, nested arrays, by-value parameters and returns.
- **--fast-math** (Phase-2 quick win): opt-in relaxed float transforms —
  builder-level fast-math flags in the seed, `fast` instruction flags in the
  textual IR of the self-hosted compiler; strict IEEE stays the default.
- **Tests**: `tests/programs/numeric_types.truck` (widths, wrapping,
  saturation, bitwise identities, shift semantics), `numeric_arrays.truck`
  (literals, records with arrays, globals, borrowing, decay, route, nested),
  `numeric_traps.truck` / `numeric_traps2.truck` (bounds/div traps), array
  error files; `bench/vec_add{,_f32}.{truck,c,rs}` benchmarks measured by
  `bench_vs_rust.py`.
- **Verification**: run_tests (all dump modes + behavior, seed vs truck2),
  sema, irgen, bootstrap fixpoint (truck1 == truck2 IR byte-identical),
  fuzz (1,600 fresh comparisons, 0 mismatches), heap (calloc == free), asan
  (clean), dispatch, time, explain — all green.

**Deferred to later v1.7 phases (per the roadmap's own order):** SIMD
intrinsics and explicit vector types, alias-analysis metadata, LTO, tensor
views, quantization formats, the parallel range form, and `std/numerics` —
ALL SHIPPED in v1.8 (see the top of CHANGELOG.md and the Phase sections
below).

## Phase 13 — v1.8: numerics, parallel runtime, ML (DONE)

The remaining roadmap phases, verified suite-wide:

- **Phase 2 (performance foundation) — DONE.** Auto-vectorization verified
  on the emitted IR (vec_add_f32: 78 vector-instruction references at -O2);
  `--fast-math` reassociation verified (21 vector loops); FMA explicit via
  `math_fma`/`math_fmaf`; 16/32/64-byte guaranteed alignment via
  `math_align_alloc`; whole-program optimization by construction (imports
  merge into one module — LTO-equivalent cross-module inlining; measured,
  not assumed); alias metadata left to LLVM's functionattrs (sound and
  derived at -O2 rather than hand-emitted); bounds-check elimination by
  construction (`route` iterators never index).
- **Phase 3 (numerical standard library) — DONE.** `std/numerics/`:
  scalar (libm f64+f32, FMA, alignment), linalg (strided views, blocked
  matmul, reductions, norms, layernorm, softmax rows), tensor (dtype-tagged
  storage, element-strided views, reshape/transpose/slice/broadcast,
  materialize — ptr-first API like std/json), quantization (INT8 with INT32
  accumulation, per-row scales, INT8 matvec/matmul, FP16 bits with RNE and
  exact denormals, INT4 packing). Correctness tests with documented
  tolerances in tests/numerics/.
- **Phase 4 (parallel computing) — DONE.** `std/parallel.truck`: threads
  (dlsym'd `export ship` tasks), seq_cst atomics (libatomic), mutex/rwlock/
  condvar/barrier, `par_for_chunks` (bounded, chunked, lock-free partials
  via chunk_id), deterministic ordered reductions; configurable worker cap
  (thermal-aware knob). Persistent cross-call pooling remains future work
  (needs first-class function addresses); spawn-per-chunk amortizes at
  chunk >= 4096.
- **Phase 5 (machine learning) — DONE.** `std/ml/`: tape autodiff (reverse
  mode over f32 vectors), stable losses, SGD/Momentum/RMSProp/Adam/AdamW +
  gradient clipping, seeded training utilities, "TRCK" checkpoint format
  (FNV-1a integrity, inference vs training exports, validate-before-
  allocate). Acceptance criteria demonstrated in tests/ml: forward pass,
  finite-difference gradient verification, training reduces loss (XOR:
  6.4 -> < 0.01), resume from checkpoint, inference loads an export.
- **Phase 6 (mobile optimization) — DONE (portable core).** Cache-blocked
  matmul, INT8 inference kernels, configurable parallelism, memory budgets,
  portable fallbacks (the library kernels are the fallback). aarch64
  cross-codegen verified (`llc -march=aarch64`, `clang -target
  aarch64-linux-gnu`); NEON runs through LLVM auto-vectorization on that
  target; sustained-performance knobs exposed as worker/batch configurables.
- **`export ship` (language v1.8)** — external-linkage plain-name functions,
  addressable via dlsym; closes most of the documented function-pointer
  gap; E050 guards `main`.
- **v1.8 language addition — new keyword `export`; E050 added to --explain;
  both compilers re-bootstrapped to fixpoint; 12 suites green including the
  new numerics/parallel/ml harnesses and an extended bench suite
  (dot_f32, matmul_f32 vs Rust/C twins).**
