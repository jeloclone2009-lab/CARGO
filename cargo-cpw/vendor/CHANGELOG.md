# v1.8 — Numerics, Parallel Runtime and ML (roadmap phases 2-6)

The remaining phases of the "Logistics v1.7 — Numerical Foundation" roadmap,
shipped as v1.8. Implemented in BOTH compilers, re-bootstrapped to fixpoint,
the full suite green (run_tests, sema, irgen, bootstrap, fuzz 800, heap,
asan, dispatch, time, explain, numerics, parallel, ml).

- **`export ship` (v1.8 language addition)** — a ship function marked
  `export` is emitted with external linkage under its plain name, making it
  addressable at runtime (`dlsym(RTLD_DEFAULT, "name")`). This closes most
  of the documented function-pointer gap: callbacks, thread tasks and
  dispatch tables can be named functions. Diagnostic E050 rejects exporting
  `main`. Implemented in both compilers; `--explain` carries the new code.
- **Numerics library (Phase 3)** — `std/numerics/`:
  `scalar.truck` (libm f64 + f32 twins, FMA, clamps, rsqrt, NaN/Inf
  predicates, 16/32/64-byte aligned allocation), `linalg.truck` (strided
  MatView/MatViewF32, zero-copy transpose/range views, blocked i-k-j matmul,
  matvec, reductions, norms, layernorm, row softmax), `tensor.truck`
  (dtype-tagged f64/f32/i32/i8/u8 storage with element-strided views,
  reshape/transpose/slice/broadcast, materialize, bounds-checked offsets),
  `quant.truck` (INT8 symmetric per-tensor/per-row quantization with INT32
  accumulation, INT8 matvec/matmul kernels, IEEE binary16 bits with
  round-to-nearest-even and exact denormal decode, INT4 nibble packing).
  Tensors follow the std/json ptr-first convention (records are never
  passed by value). Tests: tests/numerics/ (values vs documented
  tolerances, blocked-matmul spot checks, strided views, quantization
  round trips within scale/2, fp16 bit tables, int4 sign extension).
- **Parallel runtime (Phase 4)** — `std/parallel.truck`: raw threads via
  dlsym'd `export ship` tasks (par_spawn/par_join), seq_cst atomics over
  libatomic (load/store/exchange/fetch_add/fetch_sub for 32 and 64 bit),
  mutex/condvar/rwlock/barrier wrappers, `par_for_chunks` — chunked
  parallel ranges over [start, end) bounded by a configurable worker cap
  (`par_set_workers`, default min(cores, 8); the thermal-aware knob),
  disjoint ParRange chunks with chunk_id for lock-free partial results,
  deterministic ordered reductions (par_reduce_sum/mean/min/max).
  Documented: spawn-per-chunk (persistent pooling needs first-class
  function addresses); link with -l:libatomic.so.1. Tests:
  tests/parallel/par_basic.truck (20000 atomic increments across 4 threads,
  chunked sum matching the sequential result, mutex/condvar/rwlock
  behavior).
- **ML library (Phase 5)** — `std/ml/`: `autodiff.truck` (reverse-mode tape
  AD over float32 vectors; add/sub/mul/neg/tanh/relu/sigmoid/matvec/
  biasadd/fused softmax-cross-entropy; reset keeps parameters and optimizer
  state, frees activations), `losses.truck` (MSE/MAE/BCE, stable softmax,
  log-softmax, softmax-CE on raw logits, NLL, CCE), `optimizers.truck`
  (SGD, Momentum, RMSProp, Adam, AdamW with decoupled weight decay, global
  L2 gradient clipping; per-parameter state in the tape), `training.truck`
  (seeded LCG, uniform init, Fisher-Yates shuffle, argmax, memory-budget
  estimators for training vs inference profiles), `checkpoint.truck`
  ("TRCK" v1 binary format, FNV-1a integrity hash, inference exports vs
  full training checkpoints with optimizer state, validation before
  allocation). Tests: tests/ml/ml_basic.truck — finite-difference
  gradient check on every parameter of a 2-2-1 tanh MLP (rel err < 0.01),
  XOR trained with AdamW+clipping (loss 6.4 -> < 0.01), checkpoint
  save/load/resume, inference export into a fresh tape, corrupt/missing
  files rejected without allocation, memory budgets.
- **Phase 2 (performance foundation)** — verified, not just claimed:
  vec_add_f32 auto-vectorizes at -O2 (78 vector-instruction references in
  the emitted IR); --fast-math adds reassociation (21 vector loops); FMA
  is exposed explicitly (math_fma/fmaf) and contractible under
  --fast-math; guaranteed 16/32/64-byte alignment via math_align_alloc;
  whole-program optimization is by design (the loader merges every import
  into one LLVM module — LTO's cross-module inlining without an LTO flag);
  LLVM's functionattrs derives readonly/nocapture from the fully visible
  IR at -O2. Bounds-check elimination by construction: `route` iterators
  never index. New `-rdynamic` link flag makes export-addressable
  functions work; applied by both compilers.
- **Phase 6 (mobile/portability)** — cache-blocked matmul (64-tile i-k-j,
  innermost loop contiguous), INT8 kernels with INT32 accumulation (the
  quantized-inference path), configurable worker counts and batch sizes
  (thermal-aware execution), memory budget estimators, portable scalar
  fallbacks everywhere (the library kernels ARE the fallback). aarch64
  cross-compilation verified: seed-emitted IR builds to ARM64 objects via
  `llc -march=aarch64` and `clang -target aarch64-linux-gnu`.
- **Benchmarks (Part VIII)** — bench/dot_f32 and bench/matmul_f32 join the
  suite (Truck/Rust/C twins, identical sequential f32 semantics, C built
  with -ffp-contract=off). Measured on this machine (median of 3): Truck
  compiles every program faster than rustc -O (54-65ms vs 97-123ms);
  runtime parity with C (0.94x-1.19x) and 1.95x faster than Rust on
  primes_trial.

# Logistics v1.7 — CHANGELOG

## v1.7 — the numeric foundation (fixed-width types, bitwise words, arrays)

First implementation sprint of the "Logistics v1.7 — Numerical Foundation
and High-Performance Computing Roadmap" (spec: `Features to
implement/numeric.MD`, written before implementation). Implemented in the
seed (`truck.cpp`) and the self-hosted compiler (`self/truck.truck`);
bootstrap fixpoint re-verified (truck1 == truck2 IR, byte-identical); the
whole suite re-run green (run_tests, sema, irgen, fuzz 1,600 comparisons,
heap, asan, dispatch, time, explain).

- **Numeric types**: `int8`, `int16`, `uint16`, `uint32`, `uint64` and
  `float32` are new; `int64` / `uint8` / `float64` are documented aliases of
  `int` / `byte` / `float` (same type object, interchangeable everywhere, no
  conversions inserted). Existing `int`, `int32` and `byte` keep their exact
  semantics (v1.7's backwards-compatibility gate). Extern signatures map the
  new types to the exact C ABI (`float32` -> C `float`; verified against
  libm `sqrtf` on both compilers).
- **Literal adaptation**: an integer, character or float literal adopts the
  context's numeric type when its value provably fits (`seal a: int8 = -1`,
  `x: float32 + 1`, array literals `[1, 2, 3]` in `array<int8, 3>` context).
  Two bare literals keep the historical semantics (every old diagnostic is
  byte-identical); narrowing still requires `convert`.
- **Arithmetic policy (documented in numeric.MD)**: integer arithmetic wraps
  two's-complement (the `nsw` flags are gone — source semantics and LLVM
  semantics now agree); integer division/remainder by zero traps (was
  undefined); a shift count that is negative or >= the type width traps;
  `shr` is arithmetic for signed types and logical for unsigned; unary `-`
  stays invalid on unsigned types.
- **Bitwise words**: `band`, `bor`, `bxor`, `bnot` (prefix unary), `shl`,
  `shr` — word operators matching `and`/`or`/`not`, with precedence `or <
  and < bor < bxor < band < == != < relational < shifts < +- < */%` (so
  `a == 1 band b == 2` means `(a == 1) band (b == 2)`, unlike C).
- **Conversions**: the full numeric matrix through `convert<T>(e)`. Wider
  int -> narrower truncates; narrower -> wider sign/zero-extends by source
  signedness; same width reinterprets; int -> float via sitofp/uitofp;
  float -> int **saturates** (NaN -> 0, clamps at both ends — Rust `as`
  semantics, implemented with `llvm.fptosi.sat` / `llvm.fptoui.sat` in both
  compilers); `float64 -> float32` rounds to nearest; `float32 -> float64`
  is exact. `convert` also accepts the bracketed form
  (`convert<slice<int8>>(expr)`) alongside the plain one, and
  `ptr<array<T, N>> -> slice<T>` builds a borrowing view without copying.
- **Fixed-size arrays** `array<T, N>`: compile-time element count, inline
  contiguous storage (locals, globals, record and manifest fields), value
  semantics (assignment and by-value parameters copy), array literals
  `[e0, e1, ...]` with exact-count checking and element adaptation,
  bounds-checked element indexing (trap outside `0..N-1`, dropped by
  `--unchecked`), `route` over arrays without a copy, decay to a borrowing
  `slice<T>` at call arguments, `transit_mut array<T, N>` writable borrows,
  nested arrays (`array<array<int32, 2>, 2>`), by-value returns. Arrays
  never own heap storage: `transfer`/`release` are rejected (E030), slice
  views of a local array must not outlive it (E031), elements of a `seal`
  array are immutable (E005), `make array<...>` is rejected, arrays cannot
  appear in extern signatures (E025).
- **--fast-math** (Phase-2 quick win): opt-in relaxed float transforms
  (reassociation, no-NaN/no-Inf, reciprocal approximation, FMA contraction)
  — builder-level fast-math flags in the seed, `fast` instruction flags in
  the self-hosted's textual IR. Strict IEEE remains the default; results
  under the flag are not comparable across modes.
- **Benchmarks** (`bench/`, run by `bench_vs_rust.py`, median of 5): vector
  addition in int32 and float32 joins the primes pair — compile speed 50 ms
  vs rustc 126 ms; runtime parity with C and Rust on the memory-bound
  kernels (93.6 vs 93.3 ms Rust, int32; 106.9 vs 107.6 ms, float32) and
  1.95x faster than Rust on the arithmetic-heavy trial-division loop (158.0
  vs 308.5 ms), with the wrapping-arithmetic change costing nothing.
- **Tests**: `tests/programs/numeric_types.truck` (36 checks: widths,
  wrap-around at every width, saturating conversions incl. NaN, bitwise
  identities, shift semantics, alias interchange), `numeric_arrays.truck`
  (literals, element writes, copy semantics, globals, records with arrays,
  slice borrowing, call decay, transit_mut, route, nested arrays, float32
  lanes), `numeric_traps.truck` / `numeric_traps2.truck` (bounds and
  division traps, deterministic exit codes), `tests/errors/E004_array_size.truck`,
  `E021_conv_array.truck`.


## v1.6 — std/time + diagnostics + Rust comparison

- **`std/time.truck`** — clocks, calendar dates, timers and sleep in pure
  Logistics over libc (spec: `Features to implement/time.MD`, written before
  implementation). Clocks: `time_now()` (CLOCK_REALTIME), `time_mono()`
  (CLOCK_MONOTONIC), `time_epoch()`. Timers: `timer_start()` captures the
  monotonic clock; `timer_ns/us/ms(t)` and `timer_secs(t)` read elapsed time;
  calling `timer_start()` again restarts. Sleep: `sleep_ms` / `sleep_ns`
  (negative values return immediately). Calendar: `date_utc` / `date_local`
  (libc tzset + localtime_r, TZ and DST included) return a `DateTime` record
  (year, month 1..12, day, h/m/s, nsec, weekday 0=Sunday, yday 1..366,
  gmtoff); `date_days(y,m,d)` is Howard Hinnant's days_from_civil (correct
  for negative years — every division stays non-negative) and `date_epoch`
  is its exact inverse. Formatting: `date_iso` (log format), `date_iso_utc`
  (RFC 3339, numeric offset or Z), `date_http` (RFC 9110 IMF-fixdate with
  abbreviated weekday/month via the new dt_wday3/dt_mon3 helpers). Records
  are plain values; only formatter results own memory (`str_drop`); name
  lookups return static views. Tests: `tests/time/` (fixed epochs incl.
  1970-01-01 = Thursday, 2000-02-29 exists, 2100 is not a leap year,
  date_epoch(date_utc(x)) == x over positive/negative offsets, timers over a
  real sleep, TZ=UTC local==UTC, exact formatter output) run by
  `./test_time.sh` against BOTH compilers.
- **Diagnostics upgrade (both compilers, byte-identical rendering)**:
  - `--explain E0xx` — a 45-entry knowledge base with title, explanation,
    example and fix per code (E001..E049 minus the two unused numbers);
    `--explain` alone lists all codes with titles; unknown codes exit 2.
    Both tables are generated from one source (`scripts/gen_explain.py` is
    mirrored in this repo's flow) and `./test_explain.sh` compares every
    code's full output between the seed and truck2.
  - Secondary spans: E028/E029 now carry a `note:` pointing at the
    statement that moved/released the resource (`'a' was moved here`,
    `'ys' was released here`), `transfer m.f` notes point at the field's
    move (`'m.f' was moved out here`), and E005 notes the declaration
    (`'acc' was declared here`). The renderer factors one span routine
    used by errors and notes alike.
  - Help hints: E005 suggests `cargo` instead of `seal` (and "copy it into
    a 'cargo' local" for parameters), on top of the existing did-you-mean
    hints for E017/E018 and field lists for E008/E014.
  - VarSym/Diag records carry decl/move/release/field-move positions in
    both compilers; the machine-readable `--dump-diags` one-liner is
    unchanged, so dump parity over the whole corpus still holds.
- **Benchmarks vs Rust** (`bench_vs_rust.py`, rustc 1.83, clang 19, LLVM 19,
  x86-64, median of 5): compile speed primes_sieve truck 47 ms vs rustc 174
  ms (3.7x) and primes_trial 68 ms vs 128 ms (1.9x); runtime primes_sieve
  14.3 ms vs Rust 14.5 ms (parity, memory-bound) and primes_trial 203 ms vs
  409 ms (2.01x faster than Rust). Rust sources: `bench/primes_sieve.rs`,
  `bench/primes_trial.rs` (i64 cells / i64 math, same layouts as the Truck
  versions).
- **Test fixes**: the v1.6 time suite had three wrong assertions (a
  `seal` used where mutation was intended twice, `dt.weekday == i` where
  the day-of-week arithmetic needed `(i + 4) % 7`, and an epoch constant
  that was 2000-02-29 instead of 2000-03-01) — fixed; the library itself
  needed only the RFC 9110 abbreviated-name fix.
- Full suite green after the changes: run_tests (dump modes + behavior over
  the whole corpus, seed vs truck2, bootstrap fixpoint), irgen, bootstrap,
  dispatch, json, heap balance, sema, explain parity, time.

## v1.5 — the borrow checker (LCS phases 6)

The custody system's deferred "advanced safety" phase is implemented in both
compilers: mutable transits, borrow-lifetime checks, warehouse region rules,
cleanup-conflict rejection and per-field manifest transfer.

- **`transit_mut T` parameters** (mutable transits) work end to end. The ABI
  passes them by reference (`ptr<T>`): the callee's slot IS the caller's
  storage, so writes through the borrow are visible to the caller, and a
  `transit_mut` value re-borrowed into another call forwards the same storage.
  Writes to a `transit_mut` parameter are exempt from E005. Diagnostics:
  E022 (`transit_mut` needs a variable to borrow), E025 (extern parameters
  cannot be `transit`, checked for `transit_mut` too), E032 within one call
  (`a 'transit_mut' borrow must be exclusive`) — two mutable borrows of the
  same root conflict, and an immutable transit may not coexist with a
  `transit_mut` borrow of the same root in the same call.
- **Borrow conflicts across `dispatch ALL` members** (E032): the calls of a
  group run on threads, so every member's borrow of an owned resource is
  recorded and scanned — a `transit_mut` borrow may not overlap any other use
  of the same resource in another member. Plain by-value heap arguments of
  the same resource stay allowed (each member gets its own view; write
  disjoint slots as in demo_dispatch.truck).
- **E031 — a view must not outlive its owner**: delivering (or assigning to a
  longer-lived variable) a str/record view of an owned `cargo` local is
  rejected with a hint to `transfer` the owner or use a `seal` buffer. The
  v1.1 known conflict (a callee dropping a by-value slice parameter) now has
  a compile-time counterpart for view returns. `seal` buffers that hand their
  storage to the caller through a call-carrying `deliver` keep the v1.4
  manual-disposal behavior.
- **E034 — warehouse regions are tracked**: a view of a region-owned resource
  must not outlive the region (deliver or assign past the closing brace).
- **E035 — ownership must not silently escape its region**: a plain
  assignment moving a region-owned `cargo` outward is rejected with the hint
  to write `transfer` explicitly; explicit transfer stays allowed.
- **E037 — cleanup conflicts**: `drop buf.ptr` on an owned buffer, `drop
  m.f.ptr` on a manifest field and `drop addr local` are rejected — the
  compiler-generated cleanup owns that storage.
- **Manifest field transfer**: `transfer m.field` moves one field's resource
  out of a manifest (or a record received by transfer); the manifest keeps
  the rest, the moved field becomes unusable (E028 on later read, write or
  second transfer), and the new binding owns and disposes of the resource.
- **Live-alias tracking**: releasing or dropping an OWNER while a plain-copy
  alias of it is still live is E033 (the alias would dangle), mirroring the
  existing alias-side rules.
- **Ownership moves through unrooted destinations**: assigning an owned
  source (or a view of one) to a slice element / deref field (`b^.data =
  nb.ptr`, the container idiom) hands the resource over and retires the
  source, with the moved field recorded for unit-owned records.
- **heapcheck tool**: thread programs were indistinguishable from leaks —
  glibc allocates (and frees whenever it pleases) its per-thread bookkeeping
  through the interposed calloc. The preload now excludes allocations made
  inside pthread_create from the program's balance, and `tests/custody/
  group_borrows.truck` is the first dispatch ALL program verified balanced.
- **Tests**: `tests/custody/` gains transit_mut (write-through, coexisting
  immutable transits, distinct roots), regions (nested regions, explicit
  transfer out), field_transfer (field moves, remaining fields, release) and
  group_borrows (distinct mut roots, immutable borrows, disjoint slots);
  `tests/custody/errors/` gains 17 programs covering E022, E025, E031 (x2),
  E032 (x3: mut+mut, mut+imm, group), E033 (x2: release/drop owner with live
  alias), E034 (x2), E035, E037 (x2) and E028 on moved manifest fields (x3).
- **Bugfixes found while finishing the feature**: the cross-member scan's
  inner loop condition was inverted (an LVC `until j < i` runs while
  `j >= i` — it swept past the slice end and trapped the self-hosted
  compiler on any dispatch ALL program with heap arguments); the in-call
  mut/imm branches were swapped (immutable transits were recorded as
  mutable ones and transit_mut borrows were ignored, so E032/E022 never
  fired); the E031 message dropped the resource name; the typed dump printed
  `transit_mut` without the parameter type; `sm_check_group_uses` stopped
  after the first conflict instead of matching the seed's first-occurrence
  scan. Seed and self-hosted compilers agree byte-for-byte on every dump
  mode over the whole corpus again, the bootstrap fixpoint holds, and the
  full suite passes (dump modes + behavior, sema, irgen, bootstrap,
  dispatch, json, heap balance, fuzzing 4,400 fresh comparisons / 0
  mismatches).


## v1.4 — dispatch groups

- **`dispatch { ... }`** — one at a time. The statements run strictly in order
  inside their own scope (a plain block, like `warehouse` without a name).
  Anything is allowed inside; `deliver`, `abort` and `skip` pass through.
- **`dispatch ALL { ... }`** — simultaneous. Every member must be a
  `dispatch f(...)` call. Arguments are evaluated in order on the current
  thread, then every call starts on its own thread; all of them are joined at
  the closing `}`. Return values are discarded. If a thread cannot be created,
  that call runs inline, so the group still completes. Compiles to
  `pthread_create`/`pthread_join` with one generated thunk per call and links
  with `-pthread` automatically, only when a program uses `dispatch ALL`.
- **No repeated keyword**: inside a group a bare `f(args)` means
  `dispatch f(args)` (the explicit form still works). This applies to the
  group's own members only; a bare call anywhere else is still E006.
- **Diagnostics**: E047 (`dispatch ALL` member is not a dispatch call),
  E048 (empty dispatch group), E049 (`dispatch ANY/NONE {` — only `ALL` is a
  policy). Arity/type/unknown-function errors inside a group use the normal codes.
- **Your responsibility**: calls in an `ALL` group share memory. Give each call
  its own output slot (as in `demo_dispatch.truck`); the compiler does not
  detect data races.
- **Tests**: `tests/dispatch/` + `./test_dispatch.sh` (order, real parallelism
  measured by wall time, diagnostics). Verified the original seed and this seed
  agree on all 528 token/AST/diagnostic/typed dumps of the existing corpus.
- **Self-hosted compiler**: `self/truck.truck` supports dispatch groups too
  (new node kind `NK_DGROUP`; group-aware parsing of bare calls; E047/E048/E049
  in sema; `dispatch-group` in the AST and typed dumps; per-call thunks plus
  `pthread_create`/`pthread_join` in the emitted IR; `-pthread` added to the link
  step when the IR uses threads). Seed and self-hosted compilers agree on every
  dump mode and on program behavior for `tests/dispatch/` and
  `demo_dispatch.truck`, which are now part of the differential corpus
  (`run_tests.sh`, `test_sema.sh`, `test_irgen.sh`, `test_bootstrap.sh`).
  The bootstrap fixpoint holds (truck1 and truck2 emit byte-identical IR).

## v1.3.1 — the JSON module (v1.3 completion)

v1.3 shipped without `std/json.truck`; this release finishes the internet
stack's data layer and fixes the bugs the new JSON suite shook out.

- **`std/json.truck`** — RFC 8259 JSON in pure Logistics, zero dependencies.
  Parser with a full error channel (`json_try` -> `JsonResult` with `ok`,
  `val`, `err`, `pos`), lenient form (`json_parse` -> null node), and every
  accessor: `json_type/count/at/get/has/key_at`, typed getters with fallbacks
  (`json_get_str/num/int/bool`). Builders (`json_obj_new/obj_set/arr_new/
  arr_push/new_str/new_num/new_bool/null`) and both encoders
  (`json_encode`, `json_encode_pretty`). Numbers keep their original text, so
  parsed documents encode back byte-for-byte; non-finite floats encode as 0.
  \uXXXX escapes decode through proper surrogate-pair handling (emoji work),
  strict mode rejects leading zeros, bad hex, raw control bytes and depth
  > 64. Trees are released with `json_free`; results with `json_result_drop`.
- **`tests/json_unit.truck` + `test_json.sh`** — 60-assertion unit suite
  (scalars, navigation, escapes, strict errors, number text preservation,
  builders, formatting, parse-encode-parse round trips, depth limit) plus the
  heapcheck preload: every `make` in the suite is released (calloc == free).
  `demo_json.truck` (formerly json_smoke) is the walkthrough demo.
- **Bugfixes the suite caught**:
  - `json_free` iterated the key list of EVERY node up to `n` — for an array
    node `keys` is empty, so freeing `"[1,2]"` tripped the slice bounds trap
    (SIGILL). The key loop is now guarded by the object kind.
  - `json_enc_str` emitted a shorthand escape AND a `\u00xx` for the same
    control byte (`"\n\u000a"`), corrupting round trips. The control
    branch now excludes the five shorthand escapes.
  - `json_ftext_str` deleted the leading mantissa digit when a number has
    no fraction in scientific form: `0.00005` encoded as `e-5` (invalid
    JSON). The stray `len - 1` correction is gone; it encodes as `5e-5`.
- **Packaging**: the v1.3 zip accidentally included compiled binaries
  (`truck3`, the bench binaries). v1.3.1 ships sources only.
- **Robustness**: `build.sh` probes the C++ header surface once and adds the
  gcc include dir as a system dir when the container's libstdc++ headers
  confuse clang (no behavior change on normal systems); `test_sdl.sh` can
  now link SDL2 through the runtime soname (`-l:libSDL2-2.0.so.0`) on
  systems that lack the dev symlink.

## v1.3 — SDL2 graphics and an internet stack

New standard-library modules (all written in Logistics, all using LVC/LCS —
zero `if`/`loop` statements):

- **`std/sdl2.truck`** — SDL2 bindings: window + renderer setup with
  accelerated->software fallback, colors/pixels/lines/rects/fills, present,
  quit/keyboard polling, ticks/delay, and surface access for pixel readback.
  The `SdlRect`/`SdlEvent`/`SdlSurface` records match the SDL2 x86-64 C ABI.
  Link with `-lSDL2`. `demo_sdl.truck` renders an animated starfield and
  verifies the rendered frame pixel-for-pixel under the dummy video driver
  (`SDL_RenderReadPixels` + probe squares), writing the last frame as a P6
  PPM — the graphics stack is fully testable headless.
- **`std/net.truck`** — TCP over libc sockets (`getaddrinfo`, `connect`,
  `send`, `recv`, `SO_RCVTIMEO` timeouts). The `AddrInfo` record matches the
  C ABI exactly (verified against live DNS resolution).
- **`std/http.truck`** — requests-style HTTP/1.1 client over those sockets:
  `http_get/http_get_h/http_post/http_post_h/http_put/http_delete`, redirect
  following (301/302/303/307/308), Content-Length and chunked transfer
  decoding, case-insensitive `resp_header(r, "name")` lookup.
- **`std/curl.truck`** — HTTPS through libcurl's easy interface. The write
  callback is libc's own `fwrite`, resolved at runtime with `dlsym`
  (the language has no function-pointer literals) and streamed into two
  `tmpfile` handles for body and response headers. Status codes come from
  `CURLINFO_RESPONSE_CODE`.
- **`std/web.truck`** — one requests-style API over both transports
  (`web_get/web_get_h/web_post/web_post_h/web_put/web_delete`), dispatched on
  the URL scheme; plain `http://` needs no libcurl.
- **`std/html.truck`** — a pure-Logistics HTML parser with BeautifulSoup-style
  queries: `html_parse/html_find_all/html_find/html_count/html_attr/
  html_has_class/html_by_id/html_text/html_title/html_links`, tolerant of
  comments, doctype, void elements, self-closing tags, `<script>`/`<style>`
  raw text, mismatched close tags, quoted/unquoted attribute values and the
  common entities. `HtmlNode` trees own their strings and are released with
  `html_free`.

**Language change**: string literals accept the `\r` escape (HTTP needs CRLF);
added to both compilers, bootstrap fixpoint unchanged.

**Ownership discipline**: `HttpResp`/`Url` fields are owned heap copies
(`net_resp_drop` / `http_url_drop`); `resp_header` returns owned copies;
`html_links` returns owned strs. The network+HTML unit suite runs under the
LD_PRELOAD heap counter with calloc == free.

**Tests**: `test_net.sh` (local fixture server: GET/POST/redirect/chunked +
heap balance + live `http://example.com` over raw sockets + live HTTPS over
libcurl), `test_sdl.sh` (headless pixel-verified render), HTML unit suite,
`demo_http.truck` / `demo_html.truck` / `demo_sdl.truck`. Full regression
re-verified: dump modes + behavior (seed vs truck2 over the corpus incl. the
new std modules), bootstrap fixpoint, differential fuzzing 6 x 1500 rounds
(36,000 comparisons, 0 mismatches), heap and ASan suites.

## v1.2.2 — faster compilation and execution

Measured on LLVM 19 / x86-64 (sandbox); full numbers in README "Performance".

- **`-O0` now really means `-O0`.** The seed created its TargetMachine with
  the default backend level, so `-O0` still paid O2 instruction selection and
  register allocation (1.21 s to compile the compiler). It now passes
  `CodeGenOptLevel::None` for `-O0` (FastISel + fast reg-alloc, like
  `clang -O0`): self-compile of the whole compiler drops from 3.31 s to
  **0.47 s**. Default `-O2` output is unchanged (the corpus stays
  byte-identical).
- **New `-mnative` flag (both compilers).** Targets the host CPU
  (`-march=native` in the clang pipeline; the seed resolves the CPU via
  `sys::getHostCPUName` in-process, since this libLLVM does not accept the
  literal `native` CPU name). Opt-in, like Rust's `target-cpu=native`.
  Neutral on the scalar prime workloads (~1% on trial division); pays off
  where vectorization applies.
- **Bootstrap scripts build the compiler with `-O0`** (`run_tests.sh`,
  `test_bootstrap.sh`, README instructions). The compiler binary's build
  level never affects the quality of the code it emits — user programs
  always compile at the same `-O` level. Two-stage bootstrap: ~7 s ->
  **~1.0 s**.
- **Measured compile speed (unchanged defaults, now documented):** a user
  program compiles end-to-end in ~50 ms (self-hosted) / ~43 ms (seed) —
  faster than `clang -O2` on the equivalent C (~57 ms), because the Logistics
  frontend is a tiny hand-written lexer/parser over the same LLVM backend.
- Benchmark sources live in `bench/` (primes sieve + trial division,
  Logistics and C twins) with the timing harness in `scripts/bench_primes.py`.
- Full suite re-verified after the changes: run_tests, sema, irgen,
  bootstrap fixpoint, fuzz 36,000 comparisons / 0 mismatches, heap, asan.
  (The v1.1-vs-v1.2 historical regression script was skipped this round: its
  frozen v1.1 baseline binaries were lost with the recycled sandbox `/tmp`;
  behavior coverage is provided by the differential corpus.)

# Logistics v1.2.1 — CHANGELOG

## v1.2.1 — the self-hosted compiler is ONE file

- **`self/truck.truck` now contains the whole compiler** — tokens, ast, lexer,
  boxes (parser), sema, irgen, loader and the driver — merged from the eight
  split sources (12,180 lines). Sections appear in dependency order (deps
  before dependents), each introduced by a banner and its original header
  comment; inter-file `import`s are gone, the six std imports (`io`, `sys`,
  `str`, `buf`, `list_int`, `list_str`) are hoisted to the top, deduped.
  Function bodies, diagnostics strings and dump formats are byte-for-byte
  unchanged.
- **Legacy dump harnesses removed** (`lexdump`, `parsedump`, `semadump`,
  `irgendump`): the driver's own `--dump-tokens` / `--dump-ast` /
  `--dump-diags` / `--dump-typed` / `--emit-ll` modes print exactly the same
  formats, and nothing else referenced the harnesses.
- **Equivalence proven, not assumed.** The pre-merge `truck2` binary and the
  post-merge one were compared on all 110 corpus files across all four dump
  modes and on `--emit-ll` IR: byte-identical everywhere. The bootstrap was
  re-run from the single file (seed self-compile ~3.3 s) and the fixpoint
  still holds; the full suite passes (run_tests, sema, irgen, bootstrap,
  fuzz 36,000 comparisons / 0 mismatches, heap, asan, v1.1 regression).
- `test_bootstrap.sh` fixpoint inputs updated for the single-file layout
  (`self/truck.truck`, `std/io.truck`, `std/str.truck`, demo, example).

# Logistics v1.2 — CHANGELOG

This release implements the two specifications in `Features to implement/`
(`lvc.MD`, `lcs.MD`) in **both** the C++ seed compiler (`truck.cpp`) and the
self-hosted Logistics compiler (`self/`). Every dump mode is byte-identical
between the two compilers on the whole corpus, the bootstrap fixpoint still
holds (truck1 == truck2 IR), and the behavior of every pre-v1.2 program is
preserved.

## LVC — Logistics Verification Control (complete)

New keywords: `check`, `ALL`, `ANY`, `NONE`, `group`, `passed`, `failed`,
`route`, `repeat`, `until`, `cycle`, `skip`, `abort`, `handoff`.
`in`/`as` remain ordinary identifiers (contextual only).

### Checklists
- `check ALL|ANY|NONE { "name": expr ... }` — every requirement is evaluated
  exactly once, in declaration order, regardless of failures.
- `group name POLICY { ... }` — nested groups with independent policies; a
  group contributes one requirement to its parent and is recorded by group
  name + position when it fails.
- `passed { ... }` / `failed { ... }` — mutually exclusive handlers, both
  optional; `result` is a read-only `CheckResult` binding inside them.
- Built-in records `CheckResult { total, passed, failed, failures }` and
  `CheckFailure { name, requirement_index }`; `failures` is a
  `slice<CheckFailure>` in declaration order.
- Diagnostics: E040 empty checklist/group, E041 duplicate group name,
  E042 requirement must be bool, E043 handler placement/duplicates.
- Field names may now be keywords (`result.failed`), so existing records with
  such fields keep working.

### Loops and loop control
- `route item in collection` over `slice<T>` (item type `T`) and `str`
  (item type `byte`); `route i, item in collection` adds a zero-based index.
  The iteration range is fixed before the body runs.
- `repeat n as i` — count evaluated once, i starts at 0, negative counts trap.
- `until cond` — pre-test loop; `cycle` — unconditional loop.
- `skip`/`handoff` jump to the next iteration, `abort` leaves the nearest
  enclosing loop; both work inside checklist handlers.
- Loop variables are immutable and scoped to the body.
- Diagnostics: E044 route needs slice/str, E045 repeat count must be int,
  E046 until condition must be bool; loop control outside a loop keeps E011.

## LCS — Logistics Custody System (phases 1–5)

New keywords: `transit`, `transit_mut` (reserved, rejected with a hint),
`transfer`, `release`, `manifest`, `warehouse`.

- **Ownership**: a `cargo` binding whose initializer is `make` or `transfer`
  owns a heap resource and is registered for automatic disposal (in reverse
  declaration order) at scope exit, early `deliver`, `break`/`continue`,
  checklist handlers and `warehouse` blocks. `drop` and `release` mark the
  resource disposed so the automatic cleanup never double-frees.
- **Aliases**: a plain copy (`cargo b = a`, `seal b = a`, a copy of a global)
  does not move anything — the source stays the single owner and is the one
  disposed. `drop`/`release` of an alias is E033 and `transfer` of an alias is
  E030 (act on the owner instead), so an alias can never double-free it.
- **Assignment moves**: `b = a` with an owned `cargo` source makes `b` the
  owner and `a` moved (E028 on later use); `l^.data = nd` therefore hands `nd`
  to the field (the pre-v1.2 list idiom). A `seal` or global source is not
  moved and the destination becomes an alias.
- **Transfer**: `transfer x` moves ownership to the new binding and makes `x`
  unusable (E028 use of moved resource). Values returned through `deliver`
  move out of the function, so returning an owned slice (or an alias of one)
  is safe.
- **Release**: `release x` disposes explicitly; reuse and double release are
  E029. Releasing/ transferring globals is rejected (E030).
- **Transit**: `need p: transit T` declares a borrowed parameter; release,
  drop and transfer inside the function are rejected (E030/E033).
- **Warehouse**: `warehouse name { ... }` is a scoped region whose remaining
  owned resources are disposed when execution leaves it.
- **Manifest**: `manifest name { cargo f: T = v ... }` declares a record type
  and an instance in one step; `name.field` accesses members and the whole
  manifest can be transferred and released. Heap-valued members are registered
  for the same automatic cleanup. A manifest owns its members as a unit:
  `drop name.field` is E033 and `name.field = ...` is E036 (the initial
  no-partial-transfer restriction from lcs.MD).
- Diagnostics: E028, E029, E030, E033, E036 (E027 is covered by E015).

**Deferred (documented in ROADMAP.md, Phase 9):** `transit_mut`, borrow
lifetimes (E031/E032/E034/E035/E037), automatic disposal of `seal`/global
resources, transfer of individual manifest fields, and arena allocation.
Known v1.1 conflict: a callee that `drop`s a by-value slice parameter consumes
it; callers holding it in an auto-disposed `cargo` must pass `transfer x`.

## Compiler sources rewritten in LVC style

The compiler's own Logistics sources no longer use the legacy control-flow
statements. Every branch in `self/`, `std/`, `demo.truck` and `example.truck`
is now a checklist and every repetition is an LVC loop:

- 1,294 `if`/`else` statements became `check ALL` with a named requirement
  (the requirement name is the condition text; `"cond"` when it contains a
  string literal), with `passed`/`failed` handlers replacing then/else.
- 195 `loop` statements became `until` with the condition inverted (`<` ->
  `>=`, `!=` -> `==`, `not (expr)` for compound conditions) and 7 bare loops
  became `cycle`.
- 24 `break` and 36 `continue` statements became `abort` and `skip`.
- One rename: the local `result` register in `ig_check` (irgen.truck) is now
  `resal`, because `result` inside a checklist handler denotes the read-only
  `CheckResult`.

`if`, `else`, `loop`, `break` and `continue` remain valid Logistics for user
programs (the seed and the self-hosted compiler still parse and compile them,
and the whole pre-v1.2 corpus plus the fuzzer still exercise them); the
compiler sources just no longer use them. Verification after the rewrite:
bootstrap fixpoint byte-identical on all 22 source files (truck2 == truck3,
up to 85k IR lines for the full closure), `run_tests` / `test_sema` /
`test_irgen` / `test_bootstrap` / `test_fuzz` (800 fresh comparisons, 0
mismatches) / `test_heap` / `test_asan` / v1.1 regression all pass.

## Tests

- `tests/lvc/` — checklists (basic, groups), loops (all four constructs,
  index/item, skip/handoff/abort), plus `errors/` for E040–E046.
- `tests/custody/` — basic ownership, automatic cleanup paths, transfer and
  move semantics, aliases (`alias.truck`), warehouse scoping, manifests
  (value + heap members), plus `errors/` for E028/E029/E030/E033/E036.
- `run_tests.sh`, `test_sema.sh`, `test_irgen.sh`, `test_bootstrap.sh`,
  `test_fuzz.sh`, `test_asan.sh`, `test_heap.sh` — the harness scripts
  referenced by the README; the first five compare the seed against the
  self-hosted compiler (dump modes, diagnostics and program behavior), the
  last two build every custody/lvc program with AddressSanitizer+LeakSanitizer
  and with an allocation counter (calloc == free). All pass.
- Differential fuzzing (`tests/fuzz.py`) now includes the v1.2 keywords in its
  token soup; 36,000 fresh comparisons (6 seeds x 1500 rounds, 4 modes) with
  0 mismatches. The longer campaign found and fixed three seed/self divergences
  in parser error recovery (missing `break` after a bad field name in `.`
  access and record literals, a group message without the group name,
  duplicate-handler detection after both handlers were seen) and one sema
  divergence (assignment did not move an owned source in the self-hosted
  compiler).

## Notes for building in this workspace

`build.sh` falls back to `g++` and filters the absolute `libz3.so` reference
emitted by Debian's `llvm-config`, so it builds against the LLVM 19 dev
package even when only the shared library is installed.
