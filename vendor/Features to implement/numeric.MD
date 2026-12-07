# Logistics v1.7 — Numerical Foundation

Spec for the Phase-1 numeric foundation (fixed-width integer types, float32,
bitwise operations, documented conversions, and fixed-size arrays), written
before implementation, like lvc.MD, lcs.MD and time.MD. This is the first
implementation sprint of the Logistics v1.7 Numerical Foundation roadmap.

## Motivation

Logistics' type system has exactly four number types: `int` (64-bit signed),
`int32`, `byte` and `float` (64-bit). Numerical workloads — quantized
inference, compact buffers, packed flags, scientific kernels — need explicit
widths (8/16/32/64 bits, signed and unsigned), a 32-bit float, well-defined
bitwise operations, documented conversion rules, and storage whose size is
known at compile time. The roadmap document ("Logistics v1.7 — Numerical
Foundation and High-Performance Computing Roadmap") defines the priorities;
this spec pins down the exact semantics for Phase 1 so BOTH compilers can be
changed in lockstep and the bootstrap fixpoint re-established.

## Scope

In (all of it in both the seed `truck.cpp` and the self-hosted
`self/truck.truck`, verified against the corpus and re-bootstrapped):

1. Numeric types: `float32`, `float64`, `int8`, `uint8`, `int16`, `uint16`,
   `int32`, `uint32`, `int64`, `uint64`.
2. Bitwise and shift operations: `band`, `bor`, `bxor`, `bnot`, `shl`, `shr`.
3. Explicit numeric conversions through the existing `convert<T>(e)` form,
   with documented, well-defined semantics for every pair.
4. Fixed-size arrays `array<T, N>` with array literals `[a, b, c]`, bounds
   checking, borrowing into slices, and decay at call arguments.
5. `--fast-math` (opt-in relaxed floating point, Phase-2 quick win).

Out of scope for v1.7 Phase 1 (deferred, per the roadmap's own order):
SIMD/vector intrinsics, alias-analysis metadata, FMA controls beyond
`--fast-math`'s contraction, link-time optimization, tensor views,
quantization formats, the parallel range form, and `std/numerics`.

## 1. Numeric types

| Type      | Bits | Meaning            | LLVM type | Status            |
|-----------|------|--------------------|-----------|-------------------|
| `int8`    | 8    | signed two's complement   | `i8`     | new              |
| `uint8`   | 8    | unsigned                  | `i8`     | alias of `byte`  |
| `int16`   | 16   | signed                    | `i16`    | new              |
| `uint16`  | 16   | unsigned                  | `i16`    | new              |
| `int32`   | 32   | signed                    | `i32`    | existing         |
| `uint32`  | 32   | unsigned                  | `i32`    | new              |
| `int64`   | 64   | signed                    | `i64`    | alias of `int`   |
| `uint64`  | 64   | unsigned                  | `i64`    | new              |
| `float32` | 32   | IEEE-754 binary32         | `float`  | new              |
| `float64` | 64   | IEEE-754 binary64         | `double` | alias of `float` |

- `int`, `int32` and `byte` keep their existing meaning exactly (backwards
  compatibility requirement). The aliases are deliberate and documented:
  `int64` IS `int`, `uint8` IS `byte`, `float64` IS `float` — the same type
  object, interchangeable everywhere, no conversions inserted. Diagnostics
  print the canonical spelling (`int`, `byte`, `float`).
- `byte` is confirmed unsigned 8-bit (this was already its behavior: `byte`
  comparisons and division are unsigned, `byte`→wider conversions zero-extend).
- `sizeof`: `int8`/`uint8` = 1, `int16`/`uint16` = 2, `int32`/`uint32` = 4,
  `int64`/`uint64`/`float64` = 8, `float32` = 4. Alignment = size.
- `extern` signatures use the C ABI: `float32` maps to C `float`, `float64`
  to C `double`, the fixed-width integers to C's exact-width types.

## 2. Literal typing

An unsuffixed integer literal is `int` (i64), `123i32` is `int32` (existing
rule, unchanged), a character literal `'x'` is `byte`, a float literal is
`float` (binary64). There are still no implicit conversions between *values*
of different numeric types — narrowing stays explicit and loud.

The one addition: **integer, character and float literals adapt to the type
the context demands, when the value provably fits.** Literals are compile-time
constants, so nothing is lost silently:

- An integer literal (or a `-` applied to one) adapts to any signed integer
  type whose range contains the value, and to any unsigned integer type when
  the value is in `0 .. 2^width-1`. `seal a: int8 = -1` and
  `seal b: uint8 = 200` both compile; `seal c: int8 = 200` is E004.
- An integer literal adapts to `float32`/`float` when `|v| <= 2^24` (the
  largest integers float32 represents exactly), so `x + 1` works with
  `x: float32`.
- A character literal adapts to any integer type that fits its code point.
- A float literal adapts to `float32` (rounded at compile time, exactly as a
  C `1.5f` suffix would); the context must demand float32 explicitly.
- In a binary operation, an untyped numeric literal next to a non-literal
  operand takes that operand's type (checked against the fit rules above).
  Two literals keep their default types (`1 + 2` is `int` arithmetic).
- A literal that does not fit keeps its default type, so the error is the
  familiar E004 type mismatch pointing at the literal.

## 3. Arithmetic semantics (documented policy)

- **Integer overflow wraps** (two's complement), for every integer width.
  The `nsw` flags are dropped from the generated arithmetic so the source
  semantics and the LLVM semantics agree: overflow is well-defined, cheap,
  and reproducible. Use `convert` to truncate explicitly.
- **Unary `-`** is defined for signed integers and floats (wrapping).
  Unary `-` on an unsigned value is E004, exactly like `byte` today.
- **Integer division `/` and remainder `%` by zero trap** at runtime (same
  failure mechanism as a bad slice index: `llvm.trap`). Previously this was
  undefined behavior; it is now a deterministic, safe crash.
- **Float arithmetic** follows strict IEEE-754 single/double semantics by
  default. `--fast-math` opts the whole program into relaxed transforms
  (reassociation, no-NaN/no-Inf assumptions, reciprocal approximation,
  FMA contraction); strict mode remains the default. Results under
  `--fast-math` are not guaranteed to match strict mode and must not be
  compared bit-for-bit across the two modes.
- Comparisons: `< > <= >=` are signed for signed types, unsigned for
  unsigned types, ordered float compares for floats (`==`/`!=` are
  ordered/unordered respectively, so NaN != NaN).

## 4. Bitwise operations and shifts

Words, not symbols — consistent with `and`/`or`/`not`, and `^` already means
pointer dereference:

| Op     | Meaning            | Operands                | Result |
|--------|--------------------|-------------------------|--------|
| `band` | bitwise AND        | two values, same integer type | that type |
| `bor`  | bitwise OR         | same                    | that type |
| `bxor` | bitwise XOR        | same                    | that type |
| `bnot` | bitwise NOT (prefix unary) | one integer value | that type |
| `shl`  | shift left         | same                    | that type |
| `shr`  | shift right        | same                    | that type |

- Precedence, loosest to tightest: `or`, `and`, `bor`, `bxor`, `band`,
  `== !=`, `< > <= >=`, `shl shr`, `+ -`, `* / %`, unary (`- bnot not addr`).
  This puts the bitwise words between the logical words and equality —
  deliberately NOT C's precedence, so `a == 1 band b == 2` means
  `(a == 1) band (b == 2)` instead of C's classic accident.
- `shr` is arithmetic (sign-filling) for signed types, logical (zero-filling)
  for unsigned types. `shl` discards the bits shifted out (wrapping).
- **A shift count that is negative or >= the width of the type traps**
  (deterministic, like division by zero). LLVM's poison shifts are never
  generated.
- `band`/`bor`/`bxor`/`shl`/`shr` apply to every integer type (`int8` …
  `uint64`, `int`, `int32`, `byte`); operands must have the same type
  (literals adapt per §2). They do not apply to floats, bools, pointers or
  `str` (E004). `bnot` is a prefix unary like `-`; applying it to a
  non-integer is E004.

## 5. Conversions (`convert<T>(expr)`)

`convert` gains the full numeric matrix. Every case is well-defined:

| From → To                     | Semantics |
|-------------------------------|-----------|
| wider int → narrower int      | truncate the high bits (wrapping, e.g. `int` 300 → `int8` 44) |
| narrower int → wider int      | sign-extend if the source is signed, zero-extend if unsigned |
| same width, other signedness  | bit pattern is reinterpreted (no value change of bits) |
| int → float                   | exact when representable; large ints round to nearest (IEEE) |
| float → int                   | **saturating**: NaN → 0, values below the target minimum → minimum, values above the target maximum → maximum (the same policy Rust's `as` casts use; implemented with `llvm.fptosi.sat` / `llvm.fptoui.sat`) |
| float64 → float32             | round to nearest, ties to even (IEEE) |
| float32 → float64             | exact |
| ptr → int, int → ptr          | unchanged (i64, as in v1.1) |
| ptr<array<T, N>> → slice<T>   | borrowing view: { pointer to element 0, N }; no copy, see §6 |

Narrowing conversions never trap and never surprise at the source level —
they are explicit writes (`convert<int8>(x)`) with the rules above.

## 6. Fixed-size arrays

    cargo weights: array<float32, 256> = [0.0, 1.0, 2.0]
    cargo hidden:  array<float32, 192> = [0.0, ...]
    seal  n: int = 3
    dispatch use(weights, convert<slice<float32>>(addr weights))

- **Declaration**: `array<T, N>` — element type `T` (any value type,
  including records, pointers, strings, and other arrays), element count `N`
  a compile-time integer literal, `0 <= N <= 2^31 - 1`.
- **Storage**: contiguous, `N × sizeof(T)` bytes, alignment of `T`,
  size and alignment fully known at compile time. An array value is stored
  inline — in the variable's own storage, in globals, and inline inside
  records and manifests. Arrays are value types: assignment and
  parameter passing copy the whole array.
- **Initializers**: an array literal `[e0, e1, ...]` with exactly `N`
  elements. With the declared array type in context, each element is checked
  against `T` (literals adapt per §2). Without a context type, the literal
  takes the type of its first element and all elements must match. An empty
  literal `[]` is allowed only where `array<T, 0>` is expected.
- **Indexing**: `a[i]` — `i` must be `int`; a value outside `0 .. N-1` traps
  (constant bound, checked exactly like slices; `--unchecked` drops the
  check). The element is an lvalue: `a[i] = v`, `addr a[i]`, and indexing
  chained with fields (`r.arr[i]`) all work.
- **Records and manifests** may contain array fields; they are stored inline
  and copied with the record. Records containing arrays can be `make`d.
- **Borrowing as a slice**: `convert<slice<T>>(addr a)` produces a
  `{ ptr, N }` view without copying a single element. The view borrows the
  array's storage; the ordinary view rules apply (a view must not outlive
  its owner — E031 — and `addr` requires a `cargo` local, exactly as
  today). `route` also accepts arrays directly
  (`route w in weights { ... }` iterates the elements without a copy).
- **Decay at call arguments**: passing an `array<T, N>` where a `slice<T>`
  parameter is declared builds the same borrowing view at the call site —
  the array is NOT copied. The callee must not keep the view beyond the
  call (the same contract a by-value slice view already has). Every other
  position requires the explicit `convert` form.
- **Ownership**: arrays hold their storage inline, so they never own heap
  memory and never participate in custody (`transfer`/`release` of an array
  is E030, like a `seal`). An array of `str` or of records with owned fields
  does NOT automatically dispose the elements — free them yourself (same
  rule as a `seal` record).
- `make array<T, N>` is rejected (arrays are values, not heap allocations).
- `==`/`!=` are rejected for arrays (E004), like records today.
- `extern` signatures cannot take or return arrays by value (E025): pass
  `ptr<T>` or a slice instead.
- Arrays work as globals (zero-initialized before `truck.init` runs, like
  every global), as parameters (by value), as return values (by value), and
  through `transit_mut array<T, N>` (a writable borrow of the caller's
  array).

## 7. Diagnostics

No new error codes. Reused: E001 (unknown type), E004 (type mismatch —
literals out of range, bitwise on non-integers, array literal size/element
mismatch, `make array`), E021 (bad convert), E023 (indexing a temporary
array), E025 (arrays in extern signatures), E030 (transfer/release of an
array), E005 (element write through a `seal` array). `--explain` text is
unchanged.

## 8. Compiler notes

- Both compilers implement this spec. The seed (`truck.cpp`) is updated
  first (it is the bootstrap oracle), then `self/truck.truck`, then the
  bootstrap is re-run to fixpoint (truck1/truck2 byte-identical IR).
- The self-hosted compiler's irgen emits the saturating float→int casts as
  calls to `@llvm.fptosi.sat.*` / `@llvm.fptoui.sat.*` (declared on use);
  the seed uses the same intrinsics through the LLVM API.
- float32 literals round to binary32 at compile time (the self-hosted
  compiler does it with `convert<float32>` + `convert<float>` + the
  existing byte-read trick; LLVM textual IR takes float literals as
  round-to-float hex doubles, so the round trip is exact).
- Dump parity: `--dump-tokens` prints the six new keyword kinds;
  `--dump-ast` prints `array<T, N>` spellings and `(arrlit ...)` nodes;
  `--dump-typed` prints canonical type spellings (`int` for `int64`,
  `byte` for `uint8`, `float` for `float64`).
- The frontend keeps a single pass; no compile-time cost is added for
  programs that do not use the new forms.

## 9. Tests

- `tests/programs/numeric_types.truck` — widths, wrap-around behavior,
  saturating conversions, shifts and traps, bitwise identities.
- `tests/programs/numeric_arrays.truck` — literals, indexing, bounds trap,
  records with arrays, globals, decay at calls, route over arrays, slice
  borrowing, nested arrays.
- `tests/errors/E021_conv_array.truck`, `tests/errors/E004_array_size.truck`
  — diagnostics parity.
- `bench/vec_add.truck|c|rs` — the roadmap's vector-addition benchmark
  (memory throughput), measured by `bench_vs_rust.py` alongside primes.
- All existing suites re-run: run_tests, sema, irgen, bootstrap (fixpoint),
  fuzz, heap, asan, dispatch, time.
