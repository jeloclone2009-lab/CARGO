# CARGO Architecture and Mathematics

This document specifies what the implementation actually computes. Every
equation below corresponds to code in `src/model.truck`, `src/cpw.truck` or
`src/train.truck`.

## 1. Notation

| symbol | meaning | size (default) |
| --- | --- | --- |
| `V` | vocabulary size | 2,300 (see section 2) |
| `E` | embedding width | 48 (shipped model: 104) |
| `F` | FAST state width | 48 (shipped model: 136) |
| `M` | MEDIUM state width | 64 (shipped model: 168) |
| `S` | SLOW state width | 96 (shipped model: 144) |
| `D` | memory key/value width | 64 |
| `K` | maximum refinement cycles | 4 |
| `T` | truncated BPTT window | `seq_len` |

The defaults describe `config_default()`; the shipped 1,000,005-parameter model
sets `V=2300, E=104, F=136, M=168, S=144, D=64, mem_cap=512, topk=16`.

A route is a gated recurrent unit. For input `x`, previous state `h` and
parameter matrices `Wx` (`2n × in`), `Wh` (`2n × n`) and bias `b` (`2n`):

```
pre = Wx x + Wh h + b          (2n)
g   = sigmoid(pre[0:n])        update gate
c   = tanh(pre[n:2n])          candidate
h'  = g * h + (1 - g) * c      new state
```

The two gates share one matrix multiply, so a route costs `2n(in+n)` weights
and `4n(in+n)` multiply-adds per token per cycle.

## 2. Byte-level BPE tokenizer

Text never reaches the model as raw bytes. A byte-level Byte Pair Encoding
tokenizer maps text to token ids and back (`src/core.truck`):

```
ids 0..3      PAD, UNK (reserved, unused), BOS, EOS
ids 4..259    the 256 raw byte values, one token each
ids 260+i     the token produced by merge i: (a_i, b_i) -> 260 + i
```

Because every byte is a token, encoding is total: any byte string, including
arbitrary UTF-8 or binary data, round trips exactly through encode/decode.

**Training.** The classic greedy loop over a corpus sample: count adjacent
token pairs, replace the most frequent pair by a fresh token, repeat until
`merges` rules exist or the best remaining pair occurs fewer than twice. Pair
counts are maintained incrementally with exact local updates per replaced
occurrence, so one round costs a single pass over the shrinking sequence:

```
own:   (a, b)   loses one instance
left:  (L, a)   becomes (L, c)      L = previous output token
right: (b, R)   becomes (c, R)      R = next input token
```

Adjacent occurrences of a pair with `a == b` overlap ("aaa" counts two
instances, greedy replacement merges one); the right-neighbour rule removes the
overlapped instance, so the books stay balanced without ever recounting.

**Encoding.** Merges are applied in training order, one in-place compaction
pass per rule (the write index never passes the read index). A sequence starts
as `BOS, one id per byte` and ends with `EOS`.

**Serialization.** A checkpoint stores `n`, `n_merges` and the merge rules;
token byte strings are rebuilt from the rules on load, since merge `260+i` is
always the concatenation of two tokens with smaller ids. The tokenizer also
travels in a standalone `CARGOB01` file written by `cargo bpe` and accepted by
`train --vocab`.

**Pre-tokenized cache.** Encoding a multi-megabyte corpus with two thousand
rules costs one scan per rule, so `train` caches token ids in a `CARGOI01` file
keyed by corpus length, FNV-1a hash and vocabulary size, and reuses it when all
three match.

The shipped tokenizer is trained on a 2 MiB sample of the 7.9 MiB corpus with
2040 merges: 2300 tokens, 3.34 bytes per token on the sample, encode/decode
round trip exact.

## 3. Sequential routes

For token `t` with embedding `E_t`:

```
FAST    F_t = Route(E_t, F_{t-1}, Q_t)         Q_t is the refinement feedback
MEDIUM  M_t = Route(F_t, M_{t-1})
SLOW    S_t = Route(M_t, S_{t-1}, R_t)          R_t is retrieved memory
```

FAST adds a third matrix `Wq` (`2F × F`) for the feedback, so its pre-activation
is `Wx E + Wh F_{t-1} + Wq Q + b`.

The order is fixed: FAST finishes before MEDIUM reads its output, MEDIUM before
SLOW. No route is parallelised with another for the same token.

## 4. Adaptive refinement

Cycle `k` (0-based) of token `t` uses the *persistent* previous-token states,
never the previous cycle's states:

```
Q_0     = 0
Q_k     = scale * (W_fb S_{k-1} + b_fb)        for k > 0, scale = 0.25
F_k     = Route(E_t, F_{t-1}, Q_k)
M_k     = Route(F_k, M_{t-1})
S_k     = Route(M_k, S_{t-1}, R_t)
Z_k     = W_f F_k + W_m M_k + W_s S_k + W_r R_t + b_c
p_k     = sigmoid(w_h · Z_k + b_h)              halting probability
delta_k = mean |Z_k - Z_{k-1}|                  (Z_{-1} = previous token's Z)
```

The loop stops at cycle `k` when

```
k + 1 >= min_cycles  and  (p_k >= halt_tau/1000  or  delta_k < delta_eps/1000)
```

and always stops at `max_cycles`. The decision is a pure function of the model
state and configuration, so it is deterministic for a fixed checkpoint and
input. `cycles[t]` and the halting probabilities are recorded for diagnostics.

**Single commit.** After the loop, `F_t`, `M_t`, `S_t` and the previous-`Z`
buffer are overwritten exactly once with the last cycle's values. Intermediate
cycles write only to the tape.

**Truncated feedback gradient.** In the forward pass the feedback is
`Q_k = scale * (W_fb S_{k-1} + b_fb)` with `scale = 0.25`. The backward pass
gives `W_fb` and `b_fb` their gradient (treating `S_{k-1}` as a fixed input)
but does **not** propagate the gradient to `S_{k-1}`: the cycle-to-cycle loop
is cut. The loop gain is the product of four un-gated matrices, which grows
with training and made the gradient explode (NaNs) after a few thousand steps
in earlier revisions; cutting it makes the whole backward graph a DAG whose
depth is bounded by the number of cycles. The cost is a truncated gradient for
the feedback weights — the standard price of stability here, documented rather
than hidden.

**Halting training.** The halting unit is trained with a binary cross-entropy
whose label is `1` when `delta_k < delta_eps/1000`, i.e. it learns to predict
representation stability. The discrete stop decision is not differentiated.
The BCE is added to the objective with weight `halt_weight_milli/1000`
(default 0.01).

## 5. Warehouse Memory

Storage is a fixed-capacity table of `(key, value, usage, age, used)` entries.
Keys and values are `D`-dimensional; `D` is independent of `S` (values are
truncated or zero-padded on write).

**Retrieval.** The query is `q = W_mq M_{t-1}`. For every live entry the score
is the scaled dot product with the key:

```
score_j = (q · k_j) / sqrt(D)
a       = softmax(scores)      over the top mem_topk entries
R_t     = sum_j a_j v_j
```

The scale keeps scores comparable across widths, and its gradient is exactly
`scale * k_j`, which the backward pass relies on. (Cosine similarity is still
used by the write policy, where no gradient is needed.) The top-`mem_topk`
selection is discrete, so the loss is piecewise smooth in the weights; the
gradient check therefore retrieves all entries (`topk = cap`) so that the
finite differences see a smooth function.

`mem_mode = 0` scans every live entry. `mem_mode = 1` scans only the `mem_scan`
most recently written slots (a ring buffer) and falls back to nothing if that
window is empty; this bounds retrieval cost independently of capacity.

**Gradient.** Retrieval is differentiable with respect to the query:

```
dR/dq = scale * sum_j a_j (k_j - sum_l a_l k_l) (dR · v_j)
```

Keys and values are treated as constants: they are written from detached states,
so memory contents are state, not parameters. The query gradient flows into
`W_mq` and into `M_{t-1}`.

**Selective writing.** After the backward pass, each token flagged during the
forward pass writes `key = M_{K-1}`, `value = S_{K-1}`. A token is flagged when
its position satisfies the `write_every` cadence and its key novelty
`1 - max_j cosine(key, k_j)` is at least `novelty_milli/1000`. Writes are
deferred until after backward so retrieved values stay stable for gradients.

**Eviction.** When the table is full, the entry with the smallest
`usage * 16 - (clock - age)` is replaced: rarely used and old entries go first.

## 6. Consolidation and prediction

```
Z_t     = W_f F_{K-1} + W_m M_{K-1} + W_s S_{K-1} + W_r R_t + b_c
logits  = W_o Z_t + b_o
p       = softmax(logits)
```

The softmax subtracts the maximum logit before exponentiating, so it is stable
for any finite logits. Generation uses greedy argmax or temperature sampling
with an optional repetition penalty; EOS stops the loop; the maximum length is
always enforced.

## 7. CPW representation

One CPW value is one logical parameter:

```
value = (-1)^sign * M * 2^(exp - 61)
M     = c0*2^48 + c1*2^32 + c2*2^16 + c3,    c0 in [0x2000, 0x3FFF]
```

`M` is normalised into `[2^61, 2^62)`, which makes the encoding canonical and
keeps `M` inside a signed 64-bit word. The mantissa has 62 bits, so the
relative resolution is `2^-61`. Zero is the all-zero encoding with `exp = 0`.

| mode | chunks used | significant bits | relative error bound |
| --- | --- | --- | --- |
| 0 Low | c0 | 14 | 2^-13 |
| 1 Medium | c0,c1 | 30 | 2^-29 |
| 2 High | c0,c1,c2 | 46 | 2^-45 |
| 3 Full | all | 62 | 0 |

**Encoding** from float32 is exact: a float32 significand has 24 bits and is
shifted into the normalised window. NaN/Inf map to an invalid marker
(`exp = -2e9`) that `cpw_valid` rejects.

**Decoding** to float32 takes the top 24 bits of `M`, rounds to nearest even and
 rebuilds the IEEE-754 bit pattern, including denormals and overflow.

**Arithmetic.**

* Addition aligns the smaller exponent by shifting its mantissa right with
  sticky rounding (round half up), then adds signed mantissas and renormalises.
  Error: at most one ulp of the larger operand.
* Multiplication is a 4x4 limb schoolbook product with carry propagation; the
  top 64 bits are kept and renormalised. Error: below `2^-60` relative.
* Division is computed through float64 and is used only in tests and
  normalisation helpers (error `<= 2^-52` relative).
* Comparison aligns exponents and compares signed mantissas.

**Serialization** is six little-endian int32 words per value (24 bytes):
`sign, exp, c0, c1, c2, c3`.

## 8. Training

**Objective.** Sum over positions of next-token cross entropy, plus the halting
BCE. Gradients are averaged over the batch and clipped by global norm.

**Backward pass.** Analytic gradients through every executed cycle:

```
dlogits = p - onehot
dZ      = Wo^T dlogits + W_h^T dzh + (feedback term for k < K-1)
dF, dM, dS, dR from the consolidation matrices
route backward: dg = dh' (h - c), dc = dh' (1-g), dpre = [dg g (1-g); dc (1-c^2)]
```

The recurrent state gradient `dL/dF_t` enters the last cycle's `dF`, flows
through the cycle to `F_{t-1}`, and is handed to the previous token. At a chunk
boundary the accumulated state gradient is discarded, which is truncated BPTT.

The embedding gradient is accumulated across all cycles of a token and added
once per token occurrence.

**Gradient validation.** `tests/grad_test.truck` compares every parameter
gradient with a central finite difference of the same objective. Current result:
1,203 parameters, 0 mismatches, worst absolute error 2.5e-4.

**Optimizer.** AdamW with decoupled weight decay. One gradient, one moment pair
and one update per logical parameter. After the update the complete CPW
representation is re-encoded from the float32 master copy.

**Deferred memory writes.** Writes happen after the backward pass of a chunk.

**Checkpointing.** A checkpoint is written at the end of training and, when
`--ckpt-every N` is set, every N steps. `--init FILE` resumes from a checkpoint:
the architecture comes from the file, while `--steps`, `--lr-milli`, `--batch`
and `--seq-len` can change for the next phase. Training a model is therefore a
sequence of resumable phases, e.g. 6000 steps at lr 1 followed by 3000 steps at
lr 0.3.

## 9. Inference

The checkpoint is loaded, validated, and decoded once into a float32 working
copy using the selected precision mode. Generation then runs the forward pass
per token, committing state each time, and samples from the softmax. The prompt
is processed once; states are reused, never recomputed.

## 10. Persistence

```
"CARGOM01" | version | config (28 int32) | vocab | step | nparams |
CPW weights (24 B each) | Adam m (f32 bits) | Adam v (f32 bits) |
memory state | FNV-1a hash
```

Loading validates magic, version, configuration, vocabulary, parameter count,
file size and hash **before** allocating the model. A truncated or corrupted
file is rejected with a diagnostic instead of being partially loaded.

## 11. Engineering notes on the Logistics compiler

Six behaviours of the bundled compiler (v1.8) affected the implementation and
are handled explicitly:

1. **Allocation.** Two `make` expressions in one function body can share a
   stack slot, which corrupts the returned slice contents. Every buffer is
   therefore allocated in a dedicated helper (`alloc_f32`, `alloc_i32`,
   `alloc_bytes`, `alloc_cpw`).
2. **Records with slices.** Returning a record that owns slices by value can
   lose field contents. `Vocab`, `Model` and `Loaded` are heap records passed
   as `ptr<T>`.
3. **`transit_mut` records.** A `transit_mut` record parameter does not write
   through to the caller in this version; mutable records use pointers.
4. **`until`.** `until cond` repeats while `cond` is false, so every loop in
   the code base states its exit condition.
5. **`int` is 64-bit.** `int` elements are 8 bytes wide (`int32` exists
   separately), so a byte-based `memcpy` of `n * 4` silently truncates an
   `int` slice; int blocks are copied element-wise (`copy_i32`) and serialized
   as explicit little-endian `int32` via `push_i32`/`read_i32`.
6. **Reserved words and slice literals.** `need`, `want` and friends cannot be
   used as identifiers, and built-in slices cannot be constructed with a record
   literal (only `str`, a plain record, can). Exact-length results are produced
   by allocating a right-sized buffer and copying elements.
