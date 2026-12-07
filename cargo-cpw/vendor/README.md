# Logistics — truck, the self-hosted compiler (v1.8)

`truck.cpp` is the C++ seed compiler (Boxes parser -> type checker -> LLVM IR -> object -> exe).
Implements Logistics v1.0, the v1.1 systems extension (ptr, slice, fat str, extern, import,
make/drop, convert, char/int32 literals, main with argv), the v1.2 control/custody features
(LVC checklists and loops, LCS ownership and cleanup) and the v1.7 numerical foundation
(fixed-width numeric types, bitwise words, documented conversions, fixed-size arrays)
and the v1.8 numerics/parallel/ML phases (`export ship`, std/numerics, std/parallel,
std/ml — see "What is new in v1.8" below).
The compiler itself is written in
Logistics — and in the v1.2 style: `self/`, `std/`, `demo.truck` and `example.truck` use
checklists instead of `if`/`else` and `until`/`cycle` instead of `loop`, with `abort`/`skip`
for loop control, so the classic statements appear nowhere in them (they remain supported
for user programs). The whole self-hosted compiler — tokens, AST, lexer, parser (Boxes),
type checker (Sema), IR generator (IrGen), import loader and CLI driver — lives in ONE
Logistics file: `self/truck.truck` (eight sections, ~12.7k lines). Bootstrapped to fixpoint
(see ROADMAP.md).

    ./build.sh                       # builds the seed ./truck (LLVM 17+; Termux: libLLVM.so)
    ./run_tests.sh                   # seed vs self-hosted lexer/parser/sema over the corpus
    ./test_sema.sh                   # sema phase only
    ./test_irgen.sh                  # corpus binaries from self-hosted IR behave identically
    ./test_bootstrap.sh              # stage0/stage1/fixpoint, corpus on truck2
    ./test_fuzz.sh [rounds] [seed]   # differential fuzzing seed vs truck2
    ./test_asan.sh                   # custody/lvc programs under AddressSanitizer + LeakSanitizer
    ./test_heap.sh                   # calloc == free for every custody/lvc program (LD_PRELOAD counter)
    ./test_sdl.sh                    # SDL2 demo renders, verifies pixels, writes a PPM
    ./test_net.sh                    # sockets/HTTP(S)/HTML suites + heap balance + live checks
    ./test_json.sh                   # JSON unit suite + heap balance + demo
    ./test_dispatch.sh               # dispatch groups: order, parallelism, diagnostics 
    ./test_time.sh                   # std/time: clocks, dates, timers, sleep, formatting
    ./test_explain.sh                # --explain parity: every error code, seed vs truck2
    ./test_numerics.sh               # std/numerics: scalar/linalg/tensor/quantization suites
    ./test_parallel.sh               # std/parallel: threads, atomics, sync, chunked parallel-for
    ./test_ml.sh                     # std/ml: grad check, XOR training, checkpoints
    python3 bench_vs_rust.py [runs]  # compile speed + runtime vs rustc/clang (bench/)

    ./truck demo.truck -o demo       # -c, --emit-ll, -O0..-O3, -mnative, -I<dir>, -l<lib>, -L<dir>, --unchecked, --fast-math
    ./truck demo.truck --dump-tokens|--dump-ast|--dump-diags|--dump-typed
    ./truck --explain E028           # one screen of text about an error code
    ./truck --explain                # list every error code

## What is new in v1.8 — numerics, parallel runtime, ML

- `std/numerics/` — scalar math (libm f64 + f32, FMA, aligned allocation),
  linear algebra (strided views, blocked matmul, reductions), tensors
  (dtype-tagged storage + zero-copy views), quantization (INT8 with INT32
  accumulation, FP16 bits, INT4).
- `std/parallel.truck` — threads, seq_cst atomics, mutex/rwlock/condvar/
  barrier, chunked parallel ranges with a configurable worker cap,
  deterministic reductions. Link with `-lm -l:libatomic.so.1`.
- `std/ml/` — reverse-mode tape autodiff, stable losses, SGD/Momentum/
  RMSProp/Adam/AdamW, gradient clipping, XOR-scale training, "TRCK"
  checkpoints (save/resume/inference, FNV-1a integrity).
- `export ship name` — a function addressable at runtime by its plain name
  (dlsym); thread tasks and callbacks. E050 guards `main`.
- Benchmarks: `bench_vs_rust.py` now also races dot_f32 and matmul_f32
  against Rust and C twins. Test suites: `test_numerics.sh`,
  `test_parallel.sh`, `test_ml.sh`.

## Performance (measured, LLVM 19, x86-64)

- **Compile speed**: a user program compiles end-to-end in ~50 ms by the
  self-hosted compiler (~43 ms by the seed, which skips the textual-IR
  round-trip) — faster than `clang -O2` compiling the equivalent C (~43–50 ms)
  and ~2–2.7x faster than `rustc -O` on the equivalent Rust (sieve 46 ms vs
  115 ms, trial division 45 ms vs 92 ms, vec_add 50 ms vs 126 ms; `cargo`
  adds more on top). The
  whole self-hosted compiler (~464 KB, ~15.6k lines) compiles in ~0.65 s per
  stage with `-O0` (the seed lowers its backend to FastISel for `-O0` like
  clang does); the full bootstrap seed -> truck1 -> truck2 runs in ~1.3 s.
  `-O2` remains the default for user programs (measured: `-O1` is up to 61%
  slower on compute loops).
- **Runtime**: parity with C through the same LLVM backend, and at or above
  Rust's level on every shipped benchmark. Primes below 2,000,000 (148,933):
  sieve 15.0 ms vs Rust 16.6 ms vs C 14.1 ms; trial division 158 ms vs Rust
  308.5 ms (1.95x faster) vs C 157.8 ms. Vector addition (4M lanes, 50
  passes, memory-bound): int32 93.6 ms vs Rust 93.3 ms vs C 94.9 ms;
  float32 106.9 ms vs Rust 107.6 ms vs C 102.6 ms — parity where memory
  bandwidth is the limit, 1.95x where arithmetic dominates. The frontend
  ~40 ms, linking ~16 ms.
- **Opt-in knobs**: `-mnative` targets the host CPU (`-march=native`, ~1%
  on scalar loops, more where vectorization applies); `--unchecked` drops
  slice/array bounds checks (~8% on the sieve — clang already removes most
  checks it can prove); `--fast-math` allows relaxed float transforms
  (reassociation, FMA contraction) — strict IEEE remains the default.

## v1.7 — the numeric foundation

Fixed-width numbers, bitwise words, documented conversions and compile-time-
sized arrays (spec in `Features to implement/numeric.MD`; both compilers,
bootstrap fixpoint re-verified):

    import "std/io.truck"
    cargo weights: array<float32, 256> = [0.5, 1.5, 2.5]   -- exactly 256 elements
    seal x: int8 = 127
    seal w: int8 = x + 1              -- literal adapts; arithmetic wraps: -128
    seal s: slice<float32> = convert<slice<float32>>(addr weights)
    dispatch use(s)                   -- or decay at the call: dispatch use(weights)
    seal m: uint8 = 240
    seal n: int = 240 band 15 bor 1   -- band/bor/bxor/bnot, shl/shr

- **Types**: `int8 int16 int32 byte int` gain signed/unsigned siblings
  (`uint8 == byte`, `int64 == int`, `float64 == float` are documented
  aliases) plus `float32` (IEEE-754 binary32). Extern signatures get the
  C ABI for free (`float32` maps to C `float`).
- **Literals**: an integer/char/float literal adapts to the context's
  numeric type when the value provably fits (`seal a: int8 = -1`,
  `x: float32 + 1`); two literals keep the old semantics; narrowing stays
  explicit (`convert`).
- **Arithmetic**: integer overflow wraps (two's complement, documented);
  integer division/remainder by zero traps; a negative or too-large shift
  count traps; `shr` is arithmetic for signed types, logical for unsigned.
- **Bitwise words** `band bor bxor bnot shl shr` (word style, like
  `and`/`or`/`not`; precedence: or < and < bor < bxor < band < == != <
  relational < shifts < +- < */%, so `a == 1 band b == 2` means what it
  looks like).
- **Conversions**: the full numeric matrix through `convert<T>(e)` —
  narrowing truncates, widening sign/zero-extends, float->int **saturates**
  (NaN -> 0, clamps at both ends, like Rust's `as`), float32 <-> float64
  round/extend exactly, `ptr<array<T, N>> -> slice<T>` borrows.
- **Fixed-size arrays** `array<T, N>`: contiguous, size and alignment known
  at compile time, value semantics (assignment copies, records store them
  inline), literals `[1, 2, 3]` with element adaptation, bounds-checked
  indexing (trap outside `0..N-1`), `route` over arrays without a copy,
  decay to a borrowing `slice<T>` at call arguments, `transit_mut array<T, N>`
  for writable borrows, nested arrays (`array<array<int32, 2>, 2>`).
- Diagnostics reuse the existing codes (E001/E004/E021/E023/E025/E005);
  every new case has corpus tests (`tests/programs/numeric_*.truck` plus
  error files) checked byte-identically between seed and truck2.

## v1.6 — std/time and programmer-friendly diagnostics

**Time — clocks, calendar dates, timers and sleep** (`std/time.truck`, pure
Logistics over libc — no external libraries; spec in `Features to
implement/time.MD`):

    import "std/time.truck"
    seal t: Timer = dispatch timer_start()
    ...work...
    seal ms: int = dispatch timer_ms(t)        -- also timer_ns/us, timer_secs
    seal dt: DateTime = dispatch date_now_utc()
    seal stamp: str = dispatch date_iso(dt)    -- "2026-12-05 14:30:00"; owned
    dispatch str_drop(stamp)
    seal h: str = dispatch date_http(dispatch date_now_utc())
    dispatch sleep_ms(250)

- clocks: `time_now()` (wall), `time_mono()` (monotonic), `time_epoch()`;
- timers: `timer_start()`, `timer_ns/us/ms(t)`, `timer_secs(t)`;
- sleep: `sleep_ms(ms)`, `sleep_ns(ns)`;
- calendar: `date_utc/date_local(epoch, want nsec)`, `date_now_utc/local()`,
  `date_days(y,m,d)` (Hinnant days_from_civil, correct across eras),
  `date_epoch(dt)` (the exact inverse), weekday/month names;
- formatting: `date_iso`, `date_iso_utc` (RFC 3339 with numeric offset),
  `date_http` (RFC 9110 IMF-fixdate for HTTP headers).
`DateTime`/`TimeSpec`/`Timer` are plain value records; only the formatting
results own memory (`str_drop`). Timezones come from libc (`TZ`, DST
included); `tests/time/` + `./test_time.sh` verify fixed epochs, round
trips and both compilers behaving identically.

**Diagnostics** — the compilers now explain themselves (both, byte-identical):

- **`--explain E0xx`** prints one screen of text per error code (what it
  means, a fix, an example); `--explain` alone lists all 45 codes;
  `test_explain.sh` proves seed and truck2 print the same text.
- **Secondary spans**: custody errors carry a `note:` with the position of
  the move/release (`'a' was moved here`, `'ys' was released here`,
  `'m.f' was moved out here`) and E005 points at the declaration
  (`'acc' was declared here`).
- **Help hints**: E005 suggests `'cargo'` instead of `'seal'` (or copying
  a parameter into a local), E017/E018 suggest the closest name (did you
  mean), E008/E014 list the record's fields.
- The renderer shares one span routine for errors and notes; colors follow
  `--color` / `--no-color` / `NO_COLOR` / `CLICOLOR_FORCE` / tty detection
  (they did in v1.5 already); `--dump-diags` stays the stable one-line
  machine format.

## v1.4 — dispatch groups

    dispatch {                      -- one at a time, in order
      prepare()                     -- inside a group, no `dispatch` needed
      label()
    }

    dispatch ALL {                  -- simultaneous: all start together,
      work(out, 0, a)               -- joined at the closing brace
      work(out, 1, b)
    }

`ALL` members must be `dispatch` calls (E047); groups cannot be empty (E048);
`ANY`/`NONE` are not dispatch policies (E049). Calls in an `ALL` group run on
threads and share memory: give each its own output slot. See
`demo_dispatch.truck`, `tests/dispatch/`, `./test_dispatch.sh`. The
seed and the self-hosted compiler both support dispatch groups.

## v1.3 features — graphics, internet, HTML

**SDL2 graphics** (`std/sdl2.truck`, link with `-lSDL2`):

    import "std/sdl2.truck"
    cargo ctx: SdlWin = dispatch sdl_open("demo", 640, 480)
    dispatch sdl_renderer(addr ctx, 0)
    dispatch sdl_color(ctx, 20, 24, 46)
    dispatch sdl_clear(ctx)
    dispatch sdl_fill(ctx, 100, 80, 64, 64)
    dispatch sdl_present(ctx)
    check ALL { "quit or escape": dispatch sdl_quit_requested() passed { ... } }

Wrappers: `sdl_open/sdl_renderer/sdl_close/sdl_color/sdl_clear/sdl_pixel/
sdl_line/sdl_rect/sdl_fill/sdl_present/sdl_quit_requested/sdl_key_down/
sdl_ticks/sdl_delay/sdl_surface/sdl_update_window` — raw `SDL_*` externs keep
their C names for power users. The `SdlRect`/`SdlEvent`/`SdlSurface` records
match the SDL2 x86-64 C ABI field for field. `demo_sdl.truck` renders an
animated starfield and — under `SDL_VIDEODRIVER=dummy` — verifies the last
frame pixel-for-pixel through `SDL_RenderReadPixels` and writes it as a P6
PPM, so the whole graphics stack is testable headless.

**Internet — requests-style HTTP(S)** (`std/http` + `std/curl` + `std/web`,
link `-lcurl` when importing std/web):

    import "std/web.truck"
    seal r: HttpResp = dispatch web_get("https://example.com/")
    check ALL { "status": r.status == 200 passed { dispatch report(r.body) } }
    seal ct: str = dispatch resp_header(r, "content-type")   -- owned; str_drop it
    seal r2: HttpResp = dispatch web_post(url, "application/json", "{}")

- `std/net.truck` — plain TCP over libc sockets (`getaddrinfo`/`connect`/
  `send`/`recv`, `SO_RCVTIMEO` timeouts); no external libraries
- `std/http.truck` — HTTP/1.1 client over those sockets: GET/POST/PUT/DELETE,
  redirect following (301/302/303/307/308), Content-Length and chunked bodies,
  `resp_header(r, "name")` lookup
- `std/curl.truck` — HTTPS through libcurl's easy interface; the write
  callback is libc's own `fwrite` resolved with `dlsym` (streamed into two
  `tmpfile` handles for body and headers)
- `std/web.truck` — one API for both transports, dispatched on the URL scheme
- ownership: `HttpResp`/`Url` fields are owned heap copies; release with
  `net_resp_drop(r)` / `http_url_drop(u)`, `resp_header` results with `str_drop`

**HTML — BeautifulSoup-style parsing** (`std/html.truck`, pure Logistics, no
dependencies):

    seal root: ptr<HtmlNode> = dispatch html_parse(doc)
    seal lst: HtmlList = dispatch html_find_all(root, "a")
    cargo i: int = 0
    until i >= lst.len {
      seal href: str = dispatch html_attr(lst.data[i], "href")
      ...
      i = i + 1
    }
    seal title: str = dispatch html_title(root)

Tolerant of real-world markup: comments, doctype, void elements, self-closing
tags, `<script>`/`<style>` raw text, mismatched close tags, quoted/unquoted
attribute values, and the common entities (`&amp; &lt; &gt; &quot; &apos;
&nbsp; &#NN; &#xHH;`). Text children interleave with elements exactly like the
document (`html_text` = bs4 `get_text()`). `html_links(root, base)` resolves
relative hrefs. Free trees with `html_free(root)`.

**JSON — RFC 8259 in pure Logistics** (`std/json.truck`, no dependencies):

    seal r: JsonResult = dispatch json_try(text)
    check ALL {
      "parse ok": r.ok == false
      passed {
        dispatch report(r.err)
        dispatch report(" at ")
        dispatch print_int(r.pos)
      }
    }
    seal nm: ptr<Json> = dispatch json_get(r.val, "name")
    seal v: str = dispatch json_get_str(nm)
    dispatch str_drop(v)
    seal enc: str = dispatch json_encode(r.val)   -- also json_encode_pretty
    dispatch str_drop(enc)
    dispatch json_result_drop(r)

Strict parser with a real error channel (`json_try` -> `ok`/`val`/`err`/`pos`;
`json_parse` is the lenient form returning a null node), accessors
(`json_type/count/at/get/has/key_at`, typed getters with fallbacks
`json_get_str/num/int/bool`), builders (`json_obj_new/obj_set/arr_new/arr_push/
json_new_str/new_num/new_bool/null`) and both encoders (`json_encode`,
`json_encode_pretty`). Numbers keep their original text (parsed documents
re-encode byte-for-byte), \uXXXX decodes through surrogate pairs, and trees
release with `json_free` / `json_result_drop`.

**Language**: string literals gain the `\r` escape (HTTP needs CRLF).

## v1.2 features

**LVC — Logistics Verification Control** (`Features to implement/lvc.MD`)

    check ALL {                       -- ALL / ANY / NONE
      "Minimum age": age >= 18        -- every requirement is evaluated once
      group payment ANY {             -- nested groups with their own policy
        "Cash": cash
        "Card": card
      }
      passed { dispatch grant() }     -- result is available read-only
      failed { dispatch report(result.failures[0].name) }
    }

`result` has the built-in record type `CheckResult { total, passed, failed, failures }`;
`failures` is a `slice<CheckFailure>` with `name` and zero-based `requirement_index`.
A failed group is recorded by its group name and position.

    route item in items { ... }         -- slice<T> or str (bytes), collection order
    route index, item in items { ... }  -- index starts at 0
    repeat 5 as attempt { ... }         -- count evaluated once; negative count traps
    until done { ... }                  -- condition checked before every iteration
    cycle { ... }                       -- infinite loop
    skip / handoff                      -- continue with the next iteration (synonyms for now)
    abort                               -- leave the nearest enclosing loop

`abort` maps to `break` and `skip`/`handoff` to `continue`; lvc.MD leaves the skip/handoff
distinction open, so this version keeps both as continue and reserves a difference for a later
revision. `route` reads the collection once before the first iteration, so reassigning the
collection variable inside the body does not change the iteration range. A group counts as one
requirement of its parent checklist, must not be empty (E040) and group names must be unique per
checklist level (E041).

**LCS — Logistics Custody System** (`Features to implement/lcs.MD`, phases 1–5)

    cargo numbers: slice<int> = make int[100]   -- owned resource; freed at scope exit
    cargo alias: slice<int> = numbers            -- plain copy = alias, numbers stays the owner
    cargo copy: slice<int> = transfer numbers    -- move: numbers becomes invalid (E028)
    release copy                                -- explicit disposal (E029 on reuse)
    transit str                                  -- borrowed parameter type (E030/E033)
    warehouse temporary { cargo scratch: slice<int> = make int[10] ... }
    manifest delivery {                          -- record-like grouped ownership
      cargo product: int = 100
      cargo destination: str = "Davao"
    }
    dispatch report(delivery.destination)        -- field access

Automatic disposal (free, reverse declaration order) covers `cargo` locals initialized by
`make`/`transfer`, heap-valued fields of a `manifest` (at the manifest's scope exit, on `release`
of the manifest, and when the whole manifest is reassigned), at scope exit, early `deliver`,
`break`/`continue`/`abort`/`skip`/`handoff`, checklist handlers and `warehouse` blocks. Every
cleanup is guarded by an `own.<name>` flag, so a path that already released a resource never
frees it twice (`test_heap.sh` proves calloc == free for every custody test, `test_asan.sh` runs
them under AddressSanitizer/LeakSanitizer). `seal` locals and globals keep the pre-v1.2 behaviour
(no auto-disposal) to preserve every existing program.

Custody model: exactly one owner per allocation, the variable that holds the cleanup duty. A plain
copy (`cargo alias = xs`, `seal a = xs`, a copy of a global) is an *alias* — it never frees, and
`drop`/`release` of an alias is E033, `transfer` of an alias is E030 (use the owner). Assignment
moves: `vs = ws` with an owned `cargo` source makes `vs` the owner and `ws` moved (E028 on later
use); a `seal` or global source is not moved and the destination becomes an alias. `l^.data = nd`
therefore hands `nd` to the field (the pre-v1.2 list idiom). A manifest owns its fields as a unit:
`drop m.field` is E033 and `m.field = ...` is E036 (release or replace the whole manifest).
Diagnostics: E028 use-after-move, E029 use-after-release, E030 invalid transfer/release, E033
release/drop of a borrowed or aliased resource, E036 invalid manifest. E027 (duplicate declaration)
is covered by the existing E015.

## v1.5 — the borrow checker

The deferred custody checks are implemented (both compilers):

    ship setv(need p: transit_mut int, need v: int) -> void {
      p = v                    -- writes are visible to the caller (by-reference ABI)
      deliver
    }
    warehouse w { ... }        -- regions: views must not outlive them (E034),
                               -- ownership leaves only via 'transfer' (E035)

- `transit_mut` borrows exclusively: two mutable borrows of the same resource
  in one call conflict (E032), an immutable `transit` may not overlap one,
  and the same rule holds across `dispatch ALL` members (threads). E022
  rejects non-variable borrows; E025 keeps `transit`/`transit_mut` off
  externs. E031 rejects a view (str/record literal built from `.ptr`/`.len`)
  that outlives its owned `cargo` source; E037 rejects `drop buf.ptr` /
  `drop m.f.ptr` (the generated cleanup owns that storage). `transfer m.field`
  moves one manifest field out; the moved field is E028 afterwards, and the
  remaining fields stay owned by the manifest. Releasing or dropping an owner
  while a plain-copy alias of it is live is E033.

Known conflict with v1.1 code: a function that `drop`s a by-value slice parameter (`need xs:
slice<int>`) consumes the caller's resource. Callers that hold the slice in an auto-disposed `cargo`
must pass `transfer xs` (or an alias they do not own); passing the owner directly frees it twice at
scope exit. The std library's `*_free(need l: ptr<List>)` helpers take a pointer and are unaffected.

## The compiler written in LVC

The compiler dogfoods its own v1.2 features. All 1,229 branches in its Logistics sources are
`check ALL` checklists (the requirement name echoes the condition):

    check ALL {                       -- was: if l^.len == l^.data.len { ... }
      "l^.len == l^.data.len": l^.len == l^.data.len
      passed {
        cargo newcap: int = l^.data.len * 2
        check ALL {
          "newcap < 64": newcap < 64
          passed {
            newcap = 64
          }
        }
        ...
      }
    }

All 242 iterations are LVC loops (`until` with the condition inverted, `cycle` for bare
loops), and loop exits use `abort`/`skip`. Counts across `self/` + `std/` + examples:
1,517 `check`, 242 `until`, 12 `cycle`, 28 `abort`, 37 `skip` — and zero `if`/`else`/
`loop`/`break`/`continue`. The seed and the self-hosted compiler still parse the legacy
statements, so existing programs and the test corpus keep working unchanged.

## Layout

- `std/`   standard library written in Logistics:
           str, buf, io, sys, list_int/list_str/list_ptr — core
           time (clocks, calendar dates via gmtime/localtime, timers over
           the monotonic clock, sleep; ISO/RFC 3339/HTTP-date formatting) — `std/time`
           net (TCP sockets, HttpResp, timeouts) — `std/net`
           http (requests-style HTTP/1.1 client: GET/POST/PUT/DELETE, redirects,
           chunked bodies, header lookup) — `std/http`
           curl (HTTPS over libcurl, same HttpResp) — `std/curl`
           web (one requests-style API for http:// and https://) — `std/web`
           html (pure-Logistics HTML parser + BeautifulSoup-style queries:
           find_all/find/attr/has_class/text/links, entities, void elements,
           script/style raw text, tolerant of real-world markup) — `std/html`
           json (RFC 8259 parser with error channel, accessors, builders,
           compact + pretty encoders; pure Logistics) — `std/json`
           sdl2 (SDL2 graphics: window+renderer, drawing, events, keyboard,
           pixel readback) — `std/sdl2`
- `self/`  the self-hosted compiler, ONE Logistics file, verified byte-for-byte /
           behaviorally against the seed:
           `truck.truck` — the whole compiler in eight sections, in dependency order:
           tokens (token kinds) -> ast (node kinds) -> lexer (`--dump-tokens`) ->
           boxes (the parser, `--dump-ast`, multi-error recovery) -> sema (the type
           checker, `--dump-diags` / `--dump-typed`) -> irgen (textual LLVM IR emission) ->
           loader (import resolution + merge) -> the driver (CLI, pipeline, clang + cc).
           Standard modules (`std/io`, `std/sys`, `std/str`, `std/buf`, `std/list_int`,
           `std/list_str`) are imported like in any other program.
           Bootstrap: seed -> truck1 -> truck2, fixpoint = byte-identical IR.
- `tests/` differential corpus: clean programs (`kitchen.truck`, `adv_clean.truck`, multi-file
           `dep_*.truck` with import dedup and `-I` dirs), `errors/` (one broken program per
           error code, plus cascade/recovery cases), `programs/` (behavioral corpus: every
           statement, operator, convert pair, traps, exit codes), `lvc/` (checklists, loops,
           loop control and their diagnostics), `custody/` (ownership, transfer, release,
           transit, warehouse, manifest, aliases and their diagnostics), `dispatch/` (dispatch
           groups and their diagnostics), `time/` (std/time: fixed epochs, timers, sleep,
           formatting, round trips), v1.7 numeric corpus (`numeric_types.truck`,
           `numeric_arrays.truck`, `numeric_traps*.truck`, array error files), `fuzz.py`
           (differential fuzzer)
- `bench/`  benchmark twins: primes sieve + trial division, vector addition in
           int32 and float32 (`vec_add.truck|c|rs`, `vec_add_f32.truck|c|rs`) —
           measured by `bench_vs_rust.py` against rustc and clang
- `demo.truck`, `demo_sdl.truck` (SDL2 starfield, headless-verifiable),
           `demo_http.truck` (requests-style fetch), `demo_html.truck`
           (fetch + BeautifulSoup-style parse), `demo_json.truck`
           (parse/encode/accessors walkthrough), `example.truck`, `stdtest.truck`
- Console output: `dispatch report("text")` (std/io); also `eprint`, `print_int`

Rebuild the self-hosted compiler from scratch (`-O0` builds the compiler
binaries ~6x faster; it does not affect the quality of the code they emit):

    ./truck self/truck.truck -O0 -o truck1 && ./truck1 self/truck.truck -O0 -o truck2

Termux: build and run from your home folder (~), not /storage/emulated/0 (no exec permission there).
Import paths are relative to the importing file; `-I<dir>` adds search folders.
